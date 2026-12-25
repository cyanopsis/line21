// Field parity with a flywheel.
//
// In NTSC the fields always alternate A, B, A, B. The measurement (the distance from the last line sync
// to the first equalizing pulse) can occasionally be wrong during a disturbance, and then the text was drawn
// in the wrong field for one field: a jump. The flywheel counts on the alternation and only switches
// when PARITY_AGAINST measurements in a row disagree. A lost field is counted
// (the time since the previous field in whole field periods). If sync has been gone longer than
// PARITY_RESTART field periods, the flywheel restarts from the measurement.
//
// A flash save pauses core 0 (about 38 ms each time, several in a row), and the pulses meanwhile are skipped;
// the pulse clock is moved on by the pause's length, so the time since the previous field stays right. Such a gap is
// bridged: when core 0 paused in it and the pulses never stopped while core 0 ran (the caller passes 0 otherwise), the
// gap is at most PARITY_BRIDGE_MAX field periods and a whole number of them within PARITY_BRIDGE_SLACK_US, the
// alternation goes on instead of a restart. A log save pauses about once per 4 kB sector, with short runs between.
// A restart without a measurement would have to guess, and could draw the text in the swapped fields until the next save.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define FIELD_PERIOD_US   16683u   // NTSC: 1 / 59.94 Hz
#define PARITY_AGAINST      3        // measurements in a row that must disagree before the parity is switched
#define PARITY_RESTART  4        // more field periods than this without vertical sync: restart from the measurement
#define PARITY_BRIDGE_MAX       180u     // a gap of at most 3 s is bridged
#define PARITY_BRIDGE_SLACK_US  (FIELD_PERIOD_US / 4u)   // distance from a whole number of periods allowed

typedef struct {
    int kind;            // 0 = field A, 1 = field B
    int against;            // measurements in a row that have disagreed
    uint32_t deviations;     // measurements that have disagreed (counter)
    uint32_t swaps;     // times the parity was switched after PARITY_AGAINST measurements
    uint32_t restart;   // times the flywheel restarted after lost sync
    uint32_t bridged;   // gaps of core 0 pauses bridged instead of a restart
} parity_t;

// dt_us: time since the previous vertical sync. have: there is a measurement for the field. known: measured type.
// paused_us: how long core 0 stood still in that time (0 = not at all, or the pulses stopped too).
static inline int parity_next(parity_t *p, uint64_t dt_us, bool have, int known, uint64_t paused_us) {
    uint64_t n = (dt_us + FIELD_PERIOD_US / 2) / FIELD_PERIOD_US;
    if (n == 0) n = 1;
    if (n > PARITY_RESTART) {
        uint64_t whole = n * FIELD_PERIOD_US, off = dt_us > whole ? dt_us - whole : whole - dt_us;
        bool bridge = paused_us > 0 && paused_us <= dt_us && n <= PARITY_BRIDGE_MAX && off <= PARITY_BRIDGE_SLACK_US;
        if (!bridge) {
            p->kind = have ? known : !p->kind;
            p->against = 0;
            p->restart++;
            return p->kind;
        }
        p->bridged++;                        // a flash pause, not lost sync: the alternation goes on
    }
    int expected = p->kind ^ (int)(n & 1u);
    if (have && known != expected) {
        p->deviations++;
        if (++p->against >= PARITY_AGAINST) {
            p->kind = known; p->against = 0; p->swaps++;
            return p->kind;
        }
    } else if (have) {
        p->against = 0;
    }
    p->kind = expected;
    return p->kind;
}
