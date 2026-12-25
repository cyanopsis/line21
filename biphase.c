// Philips codes and brightness. See biphase.h.
#include <string.h>
#include "biphase.h"

#define PERIOD   8.056f   // one bit = 2.0 us = 8.056 samples (0.248 us per sample)
#define WINDOW  2.6f     // at most this many samples from the expected bit middle
#define FIRST   6        // the first samples may be color burst: skip them

static inline int sample_bit(const uint32_t *s, int i) { return (s[i >> 5] >> (i & 31)) & 1; }

int biphase_light(const uint32_t *samples, int count) {
    int ones = 0;
    for (int i = 0; i < count / 32; i++) ones += __builtin_popcount(samples[i]);
    return count ? (ones * 100 + count / 2) / count : 0;
}

bool biphase_read(const uint32_t *samples, uint32_t *code, int *start) {
    // All level transitions: position (between sample i-1 and i) and direction (1 = rising)
    float pos[BIPHASE_SAMPLES];
    uint8_t up[BIPHASE_SAMPLES];
    int n = 0;
    int prev = sample_bit(samples, FIRST);
    for (int i = FIRST + 1; i < BIPHASE_SAMPLES; i++) {
        int b = sample_bit(samples, i);
        if (b != prev) { pos[n] = i - 0.5f; up[n] = (uint8_t)b; n++; prev = b; }
    }
    if (n < 24) return false;

    // The middle of the first bit is one of the first transitions. Try the first three.
    for (int attempt = 0; attempt < 3 && attempt < n; attempt++) {
        uint32_t v = 0;
        float expected = pos[attempt];
        int j = attempt, bits = 0, middle[24];
        while (bits < 24) {
            // transition closest to the expected bit middle
            int best = -1; float best_dist = WINDOW;
            for (int k = j; k < n && pos[k] < expected + WINDOW; k++) {
                float d = pos[k] - expected; if (d < 0) d = -d;
                if (d < best_dist) { best_dist = d; best = k; }
            }
            if (best < 0) break;
            v = (v << 1) | up[best];
            middle[bits++] = best;
            expected = pos[best] + PERIOD;     // follows the clock from transition to transition
            j = best + 1;
        }
        if (bits < 24) continue;
        // Check: between two bit middles there is a transition (at the bit boundary) if the bits are equal, otherwise none
        bool ok = true;
        for (int b = 0; b < 23 && ok; b++) {
            int between = middle[b + 1] - middle[b] - 1;
            int equal = ((v >> (23 - b)) & 1) == ((v >> (22 - b)) & 1);
            if (between != equal) ok = false;
            else if (equal) {
                float d = pos[middle[b] + 1] - (pos[middle[b]] + pos[middle[b + 1]]) / 2;
                if (d > WINDOW || d < -WINDOW) ok = false;
            }
        }
        if (!ok) continue;
        // All valid codes start with a one (8 or F on top). Otherwise the direction of the transitions is reversed.
        if (!(v & 0x800000)) v = ~v & 0xFFFFFF;
        *code = v;
        if (start) *start = (int)(pos[attempt] + 0.5f);
        return true;
    }
    return false;
}

const char *biphase_kind(uint32_t k) {
    if (k == 0x88FFFF) return "leadin";
    if (k == 0x80EEEE) return "leadout";
    if (k == 0x82CFFF) return "stop";
    if (k == 0x87FFFF) return "clv";
    if ((k & 0xF00000) == 0xF00000) return ((k & 0x00FF00) == 0x00DD00) ? "time" : "picture";
    if ((k & 0xF00FFF) == 0x800DDD) return "chapter";
    if ((k & 0xF0F000) == 0x80E000) return "clvpicture";
    if ((k & 0xFFF000) == 0x8DC000 || (k & 0xFFF000) == 0x8BA000) return "status";
    if ((k & 0xF0F000) == 0x80D000) return "user";
    return "unknown";
}

bool biphase_counter(uint32_t k) {
    const char *s = biphase_kind(k);
    return strcmp(s, "picture") == 0 || strcmp(s, "clvpicture") == 0;
}
