// Tests the firmware's cc.c on the computer: builds line 21 signals as in EIA-608,
// samples them the way the PIO program vbi does and runs the decoding.
// Usage: cc_test
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "../cc.h"

static int parity(int c) {            // adds odd parity in bit 7
    int n = 0;
    for (int i = 0; i < 7; i++) n += (c >> i) & 1;
    return (n & 1) ? c : (c | 0x80);
}

// The signal level (0/1) at the time t us after the start of the line sync
static int level(double t, int b1, int b2, double shift) {
    const double D = 1.0 / 0.5034965;      // bit: 1.986 us
    t -= shift;
    double runin = 10.5;
    if (t >= runin && t < runin + 6.5 * D) return sin(2 * M_PI * (t - runin) / D) > 0;
    double s1 = runin + 6.5 * D + 0.5 * D; // after the run-in: two zeros, then S3
    if (t < s1 + 2 * D) return 0;
    if (t < s1 + 3 * D) return 1;           // S3
    int k = (int)((t - (s1 + 3 * D)) / D);
    if (k < 0 || k >= 16) return 0;
    int bits = b1 | (b2 << 8);
    return (bits >> k) & 1;
}

static void sample_loop(int b1, int b2, double shift, uint32_t *s) {
    memset(s, 0, 7 * 4);
    for (int i = 0; i < CC_SAMPLES; i++) {
        double t = 8.0 + i * (1.0 / (8 * 0.5034965));   // 8 samples per bit
        if (level(t, b1, b2, shift)) s[i >> 5] |= 1u << (i & 31);
    }
}

static int error = 0;

// Sends a pair through the whole chain: signal -> samples -> bytes -> text memory
static void pair(int c1, int c2, double shift) {
    uint32_t s[7];
    uint8_t b1, b2;
    sample_loop(parity(c1), parity(c2), shift, s);
    cc_line_t r = cc_read_line(s, &b1, &b2);
    if (r != CC_OK || (b1 & 0x7F) != c1 || (b2 & 0x7F) != c2) {
        printf("ERROR: %02X %02X -> result %d, %02X %02X (shift %.2f)\n",
               c1, c2, r, b1 & 0x7F, b2 & 0x7F, shift);
        error++;
    }
    cc_feed(b1, b2);
}

static void control(int c1, int c2, double f) { pair(c1, c2, f); pair(c1, c2, f); }   // sent twice

static void text(const char *t, double f) {
    for (size_t i = 0; i < strlen(t); i += 2)
        pair(t[i], t[i + 1] ? t[i + 1] : 0, f);
}

static void show_on(const char *heading, bool caps) {
    char row[2][128];
    int n = cc_text(row, caps);
    printf("%s (%d rows):\n", heading, n);
    for (int i = 0; i < n; i++) printf("  [%s]\n", row[i]);
}

int main(void) {
    double shifts[] = {-0.6, -0.3, 0.0, 0.3, 0.6};   // the position of the line sync varies a little
    for (int v = 0; v < 5; v++) {
        double f = shifts[v];
        cc_reset();
        control(0x14, 0x20, f);           // RCL: pop-on
        control(0x14, 0x2E, f);           // ENM
        control(0x14, 0x52, f);           // PAC row 14, indent 4
        text("HELLO, I'M HERE.", f);
        control(0x14, 0x72, f);           // PAC row 15
        text("WHERE IS G", f);
        pair(0x4F, 0x00, f);              // fallback: O
        control(0x13, 0x32, f);           // extended character Ö (replaces O), sent twice
        text("RAN? ", f);
        pair(0x11, 0x37, f);              // ♪
        control(0x14, 0x2F, f);           // EOC: show
        if (v == 2) { show_on("Capitals", true); show_on("Normal case", false); }
    }
    // An empty line without run-in must give nothing
    uint32_t empty[7] = {0};
    uint8_t a, b;
    if (cc_read_line(empty, &a, &b) != CC_NO_RUNIN) { printf("ERROR: empty line\n"); error++; }
    // Parity errors must be found
    uint32_t s[7];
    sample_loop(0x41, parity(0x42), 0, s);   // 0x41 has even parity without bit 7
    if (cc_read_line(s, &a, &b) != CC_PARITY_ERROR) { printf("ERROR: parity\n"); error++; }
    printf(error ? "%d ERRORS\n" : "All tests passed\n", error);
    return error != 0;
}
