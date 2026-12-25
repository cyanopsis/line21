// Decoding of IR remotes. No Pico code here, so it can be tested on a computer.
// In: the length of each level from the IR receiver in microseconds, alternating
// mark (carrier, the receiver pulls low) and space, starting with a mark.
#pragma once
#include <stdint.h>

typedef enum {
    IR_UNKNOWN,         // not recognized
    IR_REPEAT,    // NEC repeat code (the key is held down)
    IR_PULSE_DISTANCE,   // NEC, Samsung, Panasonic etc.: long start pulse, bit in the space length
    IR_PULSE_WIDTH,     // Sony etc.: start pulse, bit in the mark length
    IR_RC5,           // Philips RC5 (Manchester, 889 us)
    IR_RC6            // Philips RC6 (Manchester, 444 us)
} ir_prot_t;

typedef struct {
    ir_prot_t prot;
    uint8_t   bits;
    uint64_t  data;   // the bits in the order they arrived, without the toggle bit (RC5/RC6)
} ir_code_t;

// Decodes a frame. n = number of timings. Returns prot (IR_UNKNOWN if not recognized).
ir_prot_t ir_decode(const uint32_t *t, int n, ir_code_t *dst);

// A 32-bit code that is the same every time the same key is pressed (0 = no code)
uint32_t ir_signature(const ir_code_t *k);

// Name of the protocol, for printing
const char *ir_prot_name(ir_prot_t p);
