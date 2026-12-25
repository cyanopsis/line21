// The IR remote: measurement with PIO and DMA, decoding and key events. Runs on core 1.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "ir_decode.h"

#define IR_PIN 14            // GP14: TSOP38238 (U3) pin 1 OUT

typedef struct {
    uint32_t code;            // ir_signature: the same key gives the same code
    bool     repeat;     // the key is held down
    ir_code_t ram;            // decoded frame (for printing)
} ir_event_t;

// Starts the measurement. Called once from core 1.
void ir_start(void);

// Gets the next key event. Returns false if there is none.
bool ir_read(ir_event_t *h);

// Print all timings for each frame (key j)
extern volatile bool ir_raw;
