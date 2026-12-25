// Closed captions (EIA/CEA-608, line 21) for the subtitle box.
// Step 1: samples from U2 (GP13) -> two bytes per line.
// Step 2: bytes -> text memory (pop-on, roll-up, paint-on) for channel CC1.
// No Pico code here, so the decoding can be tested on a computer.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define CC_SAMPLES      224   // samples per line (7 words of 32 bits)
#define CC_SAMPLES_PER_BIT 8  // sampling runs at 8 x 503.5 kHz

// Result of one line
typedef enum { CC_NO_RUNIN, CC_NO_START, CC_PARITY_ERROR, CC_OK } cc_line_t;

// Looks for clock run-in, start bit and two bytes in the sample buffer.
// samples: CC_SAMPLES bits, sample i is in word i/32, bit i%32.
// b1, b2: bytes with parity bit (bit 7). Returns CC_OK if both have odd parity.
cc_line_t cc_read_line(const uint32_t *samples, uint8_t *b1, uint8_t *b2);

// True if the sample buffer contains clock run-in (used while searching for the line).
bool cc_has_runin(const uint32_t *samples);

// How much of the clock run-in lies above the CC threshold (RV1). Adds the high samples and all samples
// over whole run-in cycles to *high and *total (nothing if no run-in is found). About half is the ideal threshold:
// much more means the threshold is too low, much less too high.
void cc_runin_balance(const uint32_t *samples, uint32_t *high, uint32_t *total);

// Feeds in a byte pair (with parity bits). Returns true when the text
// on screen has changed and should be redrawn.
bool cc_feed(uint8_t b1, uint8_t b2);

// Gets the text being shown: up to two rows in UTF-8, the bottom rows.
// caps = false turns ALL-CAPS TEXT into normal case.
// Returns the number of rows (0-2).
int cc_text(char row[2][128], bool caps);

// A CC line could not be read (no run-in or start bit) while CC is found.
void cc_dropped(void);
// True if something was lost while the text now shown was written (parity error or lost line).
// The causes as bits (0 = intact)
#define CC_DAMAGE_PARITY 1u   // a character with a parity error was skipped
#define CC_DAMAGE_DROPPED  2u   // a whole CC line could not be read in the middle of the text
uint8_t cc_damaged(void);

// Clears the text memory (e.g. when the disc is changed or the signal disappears).
void cc_reset(void);
