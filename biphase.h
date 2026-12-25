// Lines in the blanking interval: Philips codes (24-bit biphase) and brightness.
// No Pico code here, so the decoding can be tested on a computer.
// Samples as in cc.h: 224 samples per line, sample i in word i/32, bit i%32, 0.248 us per sample.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define BIPHASE_SAMPLES  224

// Kind of line, as written in the log
#define CLASS_EMPTY    '-'   // almost all black
#define CLASS_WHITE    'V'   // almost all white (e.g. white flag)
#define CLASS_BIPHASE  'B'   // a complete Philips code (24 bits) decoded
#define CLASS_CC     'C'   // clock run-in for closed captions
#define CLASS_OTHER  '?'   // something else

// Share of samples that are high (above U2's threshold), 0-100 %
int biphase_light(const uint32_t *samples, int count);

// Tries to read a 24-bit biphase code. Returns true and the code (first bit on top) if all 24 bits were found.
// start: roughly where the middle of the first bit was, in samples (for the log and debugging)
bool biphase_read(const uint32_t *samples, uint32_t *code, int *start);

// Kind of code in plain text, e.g. "leadin", "picture", "chapter", "time", "status", "unknown"
const char *biphase_kind(uint32_t code);

// True if the code counts up for every frame (frame number on CAV, frame within the second on CLV)
bool biphase_counter(uint32_t code);
