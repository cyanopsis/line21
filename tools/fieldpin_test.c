// Test of the LM1881 odd/even input (fieldpin.h) on the computer
#include <stdio.h>
#include <stdlib.h>
#include "fieldpin.h"
static int error = 0;
#define CHECK(v, f, ...) do { if (!(v)) { error++; printf("ERROR: " f "\n", ##__VA_ARGS__); } } while (0)
// GP11 for a field of kind k with the assumed polarity (odd field = A = 0: pin 7 high, Q2 on, GP11 low)
static int lv(int k) { return k != 0; }
int main(void) {
    srand(7);
    // 1. Rev A: GP11 not connected, the pull-up holds it high: never trusted, the flywheel's kind is kept
    fieldpin_t f = FIELDPIN_INIT; int truth = 0, bad = 0;
    for (int i = 0; i < 10000; i++) { truth ^= 1; if (fieldpin_step(&f, 1, 1, true, truth, truth) != truth) bad++; }
    CHECK(!f.trusted && bad == 0 && f.corrected == 0, "steady level: trusted %d, bad %d", f.trusted, bad);
    // 2. Rev A with noise: a random level is never trusted
    f = (fieldpin_t)FIELDPIN_INIT; bad = 0; int ever = 0;
    for (int i = 0; i < 1000000; i++) { truth ^= 1; if (fieldpin_step(&f, rand() & 1, 1, true, truth, truth) != truth) bad++; ever |= f.trusted; }
    CHECK(!ever && bad == 0, "noise: trusted %d, bad %d", ever, bad);
    // 3. Rev B: trusted after FIELDPIN_TRUST fields, then it decides even when the flywheel is wrong
    f = (fieldpin_t)FIELDPIN_INIT; int first = -1;
    for (int i = 0; i < 100; i++) { truth ^= 1; fieldpin_step(&f, lv(truth), 1, true, truth, truth); if (f.trusted && first < 0) first = i; }
    CHECK(first == FIELDPIN_TRUST, "trusted from field %d", first);
    truth ^= 1; truth ^= 1; truth ^= 1;                 // a flash save: three fields later, the flywheel guessed wrong
    int k = fieldpin_step(&f, lv(truth), 3, false, 0, !truth);
    CHECK(k == truth && f.corrected == 1 && f.trusted, "after a gap: kind %d truth %d corrected %u", k, truth, f.corrected);
    // 4. A single wrong measurement while trusted: still trusted, the pin decides
    truth ^= 1; k = fieldpin_step(&f, lv(truth), 1, true, !truth, truth);
    CHECK(k == truth && f.trusted, "single wrong measurement");
    for (int i = 0; i < 10; i++) { truth ^= 1; fieldpin_step(&f, lv(truth), 1, true, truth, truth); }
    // 5. Three disagreements in a row: trust lost
    for (int i = 0; i < 3; i++) { truth ^= 1; fieldpin_step(&f, lv(truth), 1, true, !truth, truth); }
    CHECK(!f.trusted, "three disagreements");
    // 6. Sync lost: trust lost at once, back after FIELDPIN_TRUST + 1 fields
    for (int i = 0; i < 100; i++) { truth ^= 1; fieldpin_step(&f, lv(truth), 1, true, truth, truth); }
    CHECK(f.trusted, "trusted again");
    truth ^= 1; k = fieldpin_step(&f, lv(truth), 0, true, truth, !truth);
    CHECK(!f.trusted && k == !truth, "sync lost: the flywheel decides");
    // 7. Wrong polarity (or read too early): never trusted, disagreements counted
    f = (fieldpin_t)FIELDPIN_INIT;
    for (int i = 0; i < 1000; i++) { truth ^= 1; fieldpin_step(&f, !lv(truth), 1, true, truth, truth); ever |= f.trusted; }
    CHECK(!ever && f.disagreed == 1000 && f.agreed == 0, "wrong polarity: trusted %d disagreed %u", ever, f.disagreed);
    // 8. Level stops alternating while trusted: trust lost at once
    f = (fieldpin_t)FIELDPIN_INIT;
    for (int i = 0; i < 100; i++) { truth ^= 1; fieldpin_step(&f, lv(truth), 1, true, truth, truth); }
    truth ^= 1; k = fieldpin_step(&f, f.last, 1, false, 0, truth);
    CHECK(!f.trusted && k == truth, "no alternation");
    printf("fieldpin: %d errors\n", error);
    return error != 0;
}
