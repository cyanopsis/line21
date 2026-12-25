// The field order from the LM1881's odd/even output (Rev B).
//
// The LM1881's pin 7 is high in the odd field and low in the even field. It drives the base of an NPN transistor
// (2N3904, Q3 on Rev B, Q2 on the test adapter: 100k from pin 7, 82k base to GND) whose collector pulls GP11 low;
// GP11 has the internal pull-up. So GP11 is low in the odd field, no 5 V reaches the Pico, and the low level is driven hard (RP2350-E9 can hold a weakly driven input
// high on an A2 chip). Line21 reads GP11 just before each field start, where the field's kind must be known. The pin is trusted only when it
// has alternated in FIELDPIN_TRUST fields in a row and agreed with Line21's own measurement (parity.h) as many times;
// then it decides the field's kind, also on the first field after a flash pause or a skip, where the flywheel has to
// count or guess. On Rev A GP11 is not connected: the pull-up holds it high, it never alternates, so it is never trusted
// and the flywheel works as before. It loses the trust when it stops alternating, when PARITY_AGAINST measurements in a row disagree, or when
// the pulses stopped (sync lost).
//
// Assumption, checked in the log (S line O): the odd field (pin 7 high, GP11 low) is Line21's field A (the whole line
// before the first equalizing pulse, NTSC field 1).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "parity.h"

#define FIELDPIN_TRUST 32   // alternations and agreements in a row before the pin is trusted

typedef struct {
    int last;            // the previous read (0/1), -1 = none
    uint8_t alt;         // alternations in a row
    uint8_t agree;       // agreements with the measurement in a row
    uint8_t against;     // disagreements with the measurement in a row
    bool trusted;
    uint32_t agreed, disagreed, corrected;   // counters: measured fields that agreed / disagreed, fields the pin changed
} fieldpin_t;

#define FIELDPIN_INIT { .last = -1 }

// The kind a pin level means (0 = field A, 1 = field B).
static inline int fieldpin_kind(int level) { return level ? 1 : 0; }   // GP11 low = odd field = A

// level: GP11 now. n: field periods since the previous read (0 = the pulses stopped in between). have/known: Line21's
// measurement for this field. kind: the flywheel's kind for this field. Returns the kind to draw the field with.
static inline int fieldpin_step(fieldpin_t *f, int level, uint32_t n, bool have, int known, int kind) {
    int pk = fieldpin_kind(level);
    if (n == 0) {                                   // sync was lost: start over
        f->alt = 0; f->agree = 0; f->trusted = false; f->last = -1;
    } else if (n == 1 && f->last >= 0) {            // only consecutive fields show the alternation
        if (level != f->last) { if (f->alt < 255) f->alt++; }
        else { f->alt = 0; f->trusted = false; }
    }
    f->last = level;
    if (have) {
        if (known == pk) { f->agreed++; f->against = 0; if (f->agree < 255) f->agree++; }
        else { f->disagreed++; f->agree = 0; if (++f->against >= PARITY_AGAINST) f->trusted = false; }
    }
    if (!f->trusted && f->alt >= FIELDPIN_TRUST && f->agree >= FIELDPIN_TRUST) f->trusted = true;
    if (!f->trusted) return kind;
    if (pk != kind) f->corrected++;
    return pk;
}
