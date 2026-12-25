// Test of the flywheel (parity.h) on the computer
#include <stdio.h>
#include <stdlib.h>
#include "parity.h"
static int error = 0;
#define CHECK(v, f, ...) do { if (!(v)) { error++; printf("ERROR: " f "\n", ##__VA_ARGS__); } } while (0)
int main(void) {
    srand(1);
    // 1. Clean alternation, start from a restart
    parity_t p = {0}; int truth = 1;
    parity_next(&p, 1000000, true, truth, 0);  // first field: restart
    CHECK(p.kind == truth, "start");
    int wrong_drawn = 0;
    // 2. 10 000 fields, every 50th measurement wrong (single), every 500th missing
    for (int i = 0; i < 10000; i++) {
        truth ^= 1;
        bool have = (i % 500) != 7;
        int m = (i % 50 == 13) ? !truth : truth;
        int t = parity_next(&p, FIELD_PERIOD_US, have, m, 0);
        if (t != truth) wrong_drawn++;
    }
    CHECK(wrong_drawn == 0, "single wrong measurements gave %d wrongly drawn fields", wrong_drawn);
    printf("single errors: deviations %u swaps %u, wrongly drawn %d\n", p.deviations, p.swaps, wrong_drawn);
    // 3. Dropped field: dt = 2 periods, the parity must be the same kind as the last one + 2
    truth ^= 1; truth ^= 1;   // one field dropped
    int t = parity_next(&p, 2 * FIELD_PERIOD_US + 300, true, truth, 0);
    CHECK(t == truth, "dropped field");
    // 4. A real phase change (e.g. a skip): the measurement disagrees all the time -> swap after 3
    uint32_t before = p.swaps; int first_right = -1;
    for (int i = 0; i < 10; i++) {
        // truth keeps alternating but the phase is turned: truth = the last truth (no alternation at i==0)
        if (i > 0) truth ^= 1;
        t = parity_next(&p, FIELD_PERIOD_US, true, truth, 0);
        if (t == truth && first_right < 0) first_right = i;
    }
    CHECK(p.swaps == before + 1, "phase change: swaps %u", p.swaps - before);
    CHECK(first_right == 2, "phase change: right from field %d (expected 2, i.e. the third)", first_right);
    // 5. Sync gone 0.5 s: restart from the measurement
    truth = 0;
    t = parity_next(&p, 500000, true, truth, 0);
    CHECK(t == truth && p.restart >= 2, "restart");
    // 6. Random errors 2 %, also two in a row: no swaps if never three in a row
    parity_t q = {.kind = 1}; int s2 = 1, draw_err = 0, three = 0, against_in_row = 0;
    for (int i = 0; i < 100000; i++) {
        s2 ^= 1;
        int m = (rand() % 100 < 2) ? !s2 : s2;
        against_in_row = (m != s2) ? against_in_row + 1 : 0;
        if (against_in_row >= 3) three++;
        if (parity_next(&q, FIELD_PERIOD_US + (rand() % 200) - 100, true, m, 0) != s2) draw_err++;
    }
    printf("random 2 %%: deviations %u swaps %u (three in a row %d), wrongly drawn %d of 100000\n", q.deviations, q.swaps, three, draw_err);
    CHECK(q.swaps == (uint32_t)0 || three > 0, "swap without three in a row");
    // 7. Flash pauses (core 0 stood still) bridge a gap of whole field periods; no restart, no guess
    parity_t b = {0}; parity_next(&b, 1000000, true, 0, 0);   // start: field A
    int bk = 0;
    for (int i = 0; i < 6; i++) { bk ^= 1; parity_next(&b, FIELD_PERIOD_US, true, bk, 0); }
    uint32_t r0 = b.restart;
    bk ^= 1;                                  // 7 periods later (odd): the other kind; no measurement
    t = parity_next(&b, 7 * FIELD_PERIOD_US + 150, false, 0, 7 * FIELD_PERIOD_US - 12000);
    CHECK(t == bk && b.restart == r0 && b.bridged == 1, "bridged 7 periods without a measurement");
    // even number (12 periods, about 200 ms, of it 180 ms paused), and one wrong measurement only counts as a deviation
    t = parity_next(&b, 12 * FIELD_PERIOD_US - 80, true, !bk, 12 * FIELD_PERIOD_US - 20000);
    CHECK(t == bk && b.restart == r0 && b.bridged == 2, "bridged 12 periods, wrong measurement");
    // 3 s is the limit: 181 periods restart
    t = parity_next(&b, 181 * FIELD_PERIOD_US, true, 1, 181 * FIELD_PERIOD_US - 1000);
    CHECK(t == 1 && b.restart == r0 + 1 && b.bridged == 2, "181 periods restart from the measurement");
    // a gap without a pause restarts as before
    t = parity_next(&b, 7 * FIELD_PERIOD_US, true, 0, 0);
    CHECK(t == 0 && b.restart == r0 + 2, "no pause: restart");
    // lost sync besides the pause: the caller passes 0 (pulses stopped while core 0 ran): restart
    t = parity_next(&b, 30 * FIELD_PERIOD_US, true, 1, 0);
    CHECK(t == 1 && b.restart == r0 + 3, "sync lost besides the pause: restart");
    // not a whole number of periods (off by about half a period): restart
    t = parity_next(&b, 7 * FIELD_PERIOD_US + FIELD_PERIOD_US / 2 - 100, true, 0, 7 * FIELD_PERIOD_US);
    CHECK(t == 0 && b.restart == r0 + 4 && b.bridged == 2, "between periods: restart");
    // a log save: 32 pauses of 38 ms with 10 ms runs between (no field in them), 1.54 s = 92 periods in all
    uint32_t r1 = b.restart; int before_save = b.kind;
    t = parity_next(&b, 92 * FIELD_PERIOD_US + 40, false, 0, 32 * 38000);
    CHECK(t == before_save, "log save: 92 periods (even) keep the kind");
    CHECK(b.restart == r1 && b.bridged == 3, "log save with many pauses: bridged");
    // the limit itself: 180 periods are bridged
    t = parity_next(&b, 180 * FIELD_PERIOD_US, false, 0, 170 * FIELD_PERIOD_US);
    CHECK(b.restart == r1 && b.bridged == 4, "180 periods bridged");
    printf("bridged %u, restarts %u\n", b.bridged, b.restart);
    printf("%d errors\n", error);
    return error != 0;
}
