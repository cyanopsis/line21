// Tests ir_decode with made-up frames, with and without jitter.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_decode.h"
static uint32_t t[200]; static int n;
static int jit = 0;
static void add(uint32_t d, int mark) {              // merges equal levels
    int j = jit ? (rand() % (2 * jit + 1)) - jit : 0;
    // TSOP: a mark usually gets a little longer, a space shorter
    // Jitter and stretch per pulse (a pulse has two edges), not per half bit
    if (n % 2 == (mark ? 0 : 1)) t[n++] = (int)d + j + (jit ? (mark ? 80 : -80) : 0);
    else t[n - 1] += d;
}
static void nec(uint32_t code) { n = 0; add(9000,1); add(4500,0);
    for (int i = 0; i < 32; i++) { add(560,1); add((code >> i) & 1 ? 1690 : 560, 0); } add(560,1); }
static void samsung(uint32_t code) { n = 0; add(4500,1); add(4500,0);
    for (int i = 0; i < 32; i++) { add(560,1); add((code >> i) & 1 ? 1690 : 560, 0); } add(560,1); }
static void kaseikyo(uint64_t code) { n = 0; add(3456,1); add(1728,0);
    for (int i = 0; i < 48; i++) { add(432,1); add((code >> i) & 1 ? 1296 : 432, 0); } add(432,1); }
static void sony(uint32_t code, int bits) { n = 0; add(2400,1);
    for (int i = 0; i < bits; i++) { add(600,0); add((code >> i) & 1 ? 1200 : 600, 1); } }
static void necrep(void) { n = 0; add(9000,1); add(2250,0); add(560,1); }
static void rc5(int toggle, int adr, int cmd) {     // 14 bits, 1 = space->mark
    uint32_t v = (1u<<13)|(1u<<12)|(toggle<<11)|(adr<<6)|cmd; n = 0;
    int first = 1;
    for (int b = 13; b >= 0; b--) { int bit = (v >> b) & 1;
        if (bit) { if (!first) add(889,0); add(889,1); } else { add(889,1); add(889,0); }
        first = 0; }
    if (n % 2 == 0) n--;                             // does not end on a space
}
static void rc6(int toggle, int mode, uint32_t data, int bits) {
    n = 0; add(2666,1); add(889,0);
    // start bit 1: mark, space
    add(444,1); add(444,0);
    for (int b = 2; b >= 0; b--) { int bit = (mode >> b) & 1; if (bit) { add(444,1); add(444,0);} else { add(444,0); add(444,1);} }
    if (toggle) { add(888,1); add(888,0);} else { add(888,0); add(888,1);}
    for (int b = bits - 1; b >= 0; b--) { int bit = (data >> b) & 1; if (bit) { add(444,1); add(444,0);} else { add(444,0); add(444,1);} }
    if (n % 2 == 0) n--;
}
static uint32_t try_frame(const char *name) {
    ir_code_t k; ir_prot_t p = ir_decode(t, n, &k);
    uint32_t s = ir_signature(&k);
    printf("%-26s n=%3d -> %-24s %2d bits data=%012llX sig=%08X\n", name, n, ir_prot_name(p), k.bits, (unsigned long long)k.data, s);
    return s;
}
#define SAME(a, b) do { printf("  same: %s\n", (a) == (b) ? "yes" : "NO"); if ((a) != (b) && jit <= 100) error++; } while (0)
int main(void) {
    // A return code. Up to +-100 us (plus the 80 us stretch) every pair must match; +-120 us is shown
    // for information only (RC6 t=1 can then be read as Sony).
    static const int jitters[] = {0, 100, 120};
    int error = 0;
    srand(1);
    for (int ji = 0; ji < 3; ji++) {
        jit = jitters[ji];
        printf("--- jitter +-%d us%s ---\n", jit, jit > 100 ? " (information only, beyond the tolerance)" : "");
        uint32_t a, b;
        nec(0xF708FB04); a = try_frame("NEC button 1"); nec(0xF708FB04); b = try_frame("NEC button 1 again");
        SAME(a, b);
        nec(0xF609FB04); try_frame("NEC button 2");
        necrep(); try_frame("NEC repeat");
        samsung(0xE01FE0E0); try_frame("Samsung");
        kaseikyo(0x0000BC9D0100A002ULL); try_frame("Panasonic (Kaseikyo)");
        sony(0x12 | (1<<7), 12); try_frame("Sony 12");
        sony(0x12 | (0x1A<<7), 15); try_frame("Sony 15");
        rc5(0, 5, 17); a = try_frame("RC5 t=0"); rc5(1, 5, 17); b = try_frame("RC5 t=1 (same button)");
        SAME(a, b);
        rc5(0, 5, 16); try_frame("RC5 other button");
        rc5(0, 0, 0x3F); try_frame("RC5 cmd 3F");
        rc6(0, 0, 0x000C, 16); a = try_frame("RC6 t=0"); rc6(1, 0, 0x000C, 16); b = try_frame("RC6 t=1 (same button)");
        SAME(a, b);
        rc6(0, 0, 0x0010, 16); try_frame("RC6 other button");
        rc6(0, 6, 0x800F0422, 32); a = try_frame("RC6 MCE"); rc6(1, 6, 0x800F8422, 32); b = try_frame("RC6 MCE other toggle");
        SAME(a, b);
    }
    printf(error ? "%d ERRORS\n" : "All tests passed\n", error);
    return error != 0;
}
