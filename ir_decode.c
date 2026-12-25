// Decoding of IR remotes. See ir_decode.h.
#include <string.h>
#include "ir_decode.h"

const char *ir_prot_name(ir_prot_t p) {
    switch (p) {
        case IR_REPEAT:  return "NEC repeat";
        case IR_PULSE_DISTANCE: return "pulse distance (NEC etc.)";
        case IR_PULSE_WIDTH:   return "pulse width (Sony etc.)";
        case IR_RC5:         return "RC5";
        case IR_RC6:         return "RC6";
        default:             return "unknown";
    }
}

static int within(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }

// Manchester: the timings (from index first) are split into half bits of unit us.
// The receiver makes marks longer and spaces shorter; delta (us) is subtracted from
// the marks and added to the spaces before the timings are rounded.
// Level 1 = mark. Returns the number of half bits, or -1 if a timing does not fit.
static int half_bits(const uint32_t *t, int n, int first, uint32_t unit, int max_units,
                     int delta, uint8_t *h, int max) {
    int k = 0;
    for (int i = first; i < n; i++) {
        int d = (int)t[i] + (((i - first) % 2 == 0) ? -delta : delta);
        if (d < 0) d = 0;
        int count = (d + (int)unit / 2) / (int)unit;
        if (count < 1 || count > max_units) return -1;
        uint8_t level = ((i - first) % 2 == 0) ? 1 : 0;   // the first timing is a mark
        for (int j = 0; j < count && k < max; j++) h[k++] = level;
    }
    return k;
}

// Refines delta: the mean deviation from the nearest whole unit for the marks
// and for the spaces (with the current delta) is evened out.
static int refine(const uint32_t *t, int n, int first, int unit, int delta) {
    for (int turns = 0; turns < 2; turns++) {
        long sm = 0, ss = 0; int nm = 0, ns = 0;
        for (int i = first; i < n; i++) {
            int mark = ((i - first) % 2 == 0);
            int d = (int)t[i] + (mark ? -delta : delta);
            int count = (d + unit / 2) / unit;
            if (count < 1) count = 1;
            int r = d - count * unit;
            if (mark) { sm += r; nm++; } else { ss += r; ns++; }
        }
        if (!nm || !ns) break;
        delta += (int)((sm / nm - ss / ns) / 2);
        if (delta < 0) delta = 0;
        if (delta > 300) delta = 300;
    }
    return delta;
}

static ir_prot_t rc5(const uint32_t *t, int n, ir_code_t *dst) {
    uint8_t h[64];
    h[0] = 0;                                    // the first half of the start bit is space (idle)
    int delta = (int)t[0] > 1333 ? (int)t[0] - 1778 : (int)t[0] - 889;   // the first mark: 1 or 2 units
    if (delta < 0) delta = 0;
    if (delta > 300) delta = 300;
    delta = refine(t, n, 0, 889, delta);
    int k = half_bits(t, n, 0, 889, 2, delta, h + 1, 62);
    if (k < 0) return IR_UNKNOWN;
    k += 1;
    while (k < 28) h[k++] = 0;                   // the last half bit may be idle
    uint32_t v = 0;
    for (int b = 0; b < 14; b++) {
        uint8_t a = h[2 * b], c = h[2 * b + 1];
        if (a == 0 && c == 1) v = (v << 1) | 1;
        else if (a == 1 && c == 0) v = v << 1;
        else return IR_UNKNOWN;
    }
    if (!(v & 0x2000)) return IR_UNKNOWN;          // S1 must be 1
    dst->prot = IR_RC5;
    dst->bits = 14;
    dst->data = v & ~0x0800u;                     // the toggle bit (T) is not counted
    return IR_RC5;
}

static ir_prot_t rc6(const uint32_t *t, int n, ir_code_t *dst) {
    uint8_t h[160];
    // The stretch is estimated from the start pulse (6T = 2664 us mark, 2T = 888 us space)
    int delta = (((int)t[0] - 2664) + (888 - (int)t[1])) / 2;
    if (delta < 0) delta = 0;
    if (delta > 200) delta = 200;
    delta = refine(t, n, 2, 444, delta);
    int k = half_bits(t, n, 2, 444, 3, delta, h, 158);  // after the start pulse
    if (k < 12) return IR_UNKNOWN;
    if (k % 2) h[k++] = 0;
    // Start bit (1 = mark, space), three mode bits, the toggle bit with double halves
    if (!(h[0] == 1 && h[1] == 0)) return IR_UNKNOWN;
    uint32_t mode = 0;
    for (int b = 0; b < 3; b++) {
        uint8_t a = h[2 + 2 * b], c = h[3 + 2 * b];
        if (a == c) return IR_UNKNOWN;
        mode = (mode << 1) | a;
    }
    if (!(h[8] == h[9] && h[10] == h[11] && h[8] != h[10])) return IR_UNKNOWN;
    uint64_t v = 0;
    int bits = 0;
    for (int i = 12; i + 1 < k && bits < 32; i += 2) {
        if (h[i] == h[i + 1]) break;
        v = (v << 1) | h[i];
        bits++;
    }
    if (bits < 8) return IR_UNKNOWN;
    if (mode == 6 && bits == 32) v &= ~(uint64_t)0x8000;   // Microsoft MCE: toggle bit in the data
    dst->prot = IR_RC6;
    dst->bits = (uint8_t)bits;
    dst->data = ((uint64_t)mode << 32) | v;
    return IR_RC6;
}

// Threshold halfway between the shortest and longest timing among t[first], t[first+2], ...
// Returns 0 if all timings are equally long (then all bits are 0).
static uint32_t threshold(const uint32_t *t, int n, int first) {
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int i = first; i < n; i += 2) { if (t[i] < lo) lo = t[i]; if (t[i] > hi) hi = t[i]; }
    if (hi < lo + lo / 2) return 0xFFFFFFFFu;     // no clear difference
    return (lo + hi) / 2;
}

ir_prot_t ir_decode(const uint32_t *t, int n, ir_code_t *dst) {
    memset(dst, 0, sizeof *dst);
    if (n < 3) return IR_UNKNOWN;
    // NEC repeat: 9 ms mark, 2.25 ms space, short mark
    if (n <= 4 && within(t[0], 7500, 10500) && within(t[1], 1700, 2800)) {
        dst->prot = IR_REPEAT;
        return IR_REPEAT;
    }
    if (t[0] > 2000) {                                  // long start pulse
        if (within(t[0], 2000, 3300) && within(t[1], 700, 1150)) {
            if (rc6(t, n, dst) == IR_RC6) return IR_RC6;
        }
        if (t[1] < 1150 && n >= 9) {                     // pulse width (Sony): the bits are in the marks
            uint64_t v = 0;
            int bits = 0;
            uint32_t thr = threshold(t, n, 2);
            for (int i = 2; i < n && bits < 64; i += 2, bits++)
                v = (v << 1) | (t[i] > thr ? 1u : 0u);
            dst->prot = IR_PULSE_WIDTH;
            dst->bits = (uint8_t)bits;
            dst->data = v;
            return IR_PULSE_WIDTH;
        }
        if (t[1] >= 1150 && n >= 9) {                    // pulse distance: the bits are in the spaces
            uint64_t v = 0;
            int bits = 0;
            uint32_t thr = threshold(t, n - 1, 3);         // the spaces between the data bits
            for (int i = 3; i < n && bits < 64; i += 2, bits++)
                v = (v << 1) | (t[i] > thr ? 1u : 0u);
            dst->prot = IR_PULSE_DISTANCE;
            dst->bits = (uint8_t)bits;
            dst->data = v;
            return IR_PULSE_DISTANCE;
        }
        return IR_UNKNOWN;
    }
    if (within(t[0], 600, 2100)) return rc5(t, n, dst);
    return IR_UNKNOWN;
}

uint32_t ir_signature(const ir_code_t *k) {
    if (k->prot == IR_UNKNOWN || k->prot == IR_REPEAT) return 0;
    // FNV-1a over protocol, number of bits and data
    uint32_t h = 2166136261u;
    uint8_t b[10] = { (uint8_t)k->prot, k->bits };
    for (int i = 0; i < 8; i++) b[2 + i] = (uint8_t)(k->data >> (8 * i));
    for (int i = 0; i < 10; i++) { h ^= b[i]; h *= 16777619u; }
    return h ? h : 1;
}
