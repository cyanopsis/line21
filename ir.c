// The IR remote. See ir.h.
// The PIO program ir_measure puts the length of each level in the RX FIFO. A DMA channel moves them to
// a ring buffer in RAM, so that nothing is lost while core 1 draws or handles Wi-Fi.
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "ir.pio.h"
#include "ir.h"

#define RING      256                 // words in the ring buffer (1 kB, must be 2^n)
#define FRAME_MAX   160                 // timings per frame
#define GAP_US  10000               // a space longer than 10 ms separates two frames
#define QUIET_US   12000               // no new timing for 12 ms: the frame is complete
#define REPEAT_US 160000              // same code again within 160 ms = the key is held down

volatile bool ir_raw = false;

static uint32_t ring[RING] __attribute__((aligned(RING * 4)));
static int dma_chan = -1;
static uint32_t read_pos = 0;          // next word to read

static uint32_t ram[FRAME_MAX];
static int frame_n = 0;
static bool skip_space = false;      // the next value is the gap between two frames
static uint64_t t_last_data = 0;

static uint32_t latest_code = 0;
static uint64_t t_last_frame = 0;

void ir_start(void) {
    PIO pio;
    uint sm, offset;
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&ir_measure_program, &pio, &sm, &offset, IR_PIN, 1, true)) {
        printf("IR: no free PIO state machine, the remote does not work\n");
        return;
    }
    pio_sm_config c = ir_measure_program_get_default_config(offset);
    sm_config_set_in_pins(&c, IR_PIN);
    sm_config_set_jmp_pin(&c, IR_PIN);
    sm_config_set_in_shift(&c, false, false, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    sm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) / 2000000.0f);
    pio_gpio_init(pio, IR_PIN);
    gpio_pull_up(IR_PIN);                      // the TSOP has its own pull-up; the internal one does no harm
    pio_sm_set_consecutive_pindirs(pio, sm, IR_PIN, 1, false);
    pio_sm_init(pio, sm, offset, &c);

    dma_chan = dma_claim_unused_channel(true);
    dma_channel_config d = dma_channel_get_default_config(dma_chan);
    channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
    channel_config_set_read_increment(&d, false);
    channel_config_set_write_increment(&d, true);
    channel_config_set_ring(&d, true, 10);    // the write address wraps after 1 kB
    channel_config_set_dreq(&d, pio_get_dreq(pio, sm, false));
    dma_channel_configure(dma_chan, &d, ring, &pio->rxf[sm], dma_encode_transfer_count(0x0FFFFFFF), true);
    pio_sm_set_enabled(pio, sm, true);
    printf("IR: receiver on GP%d is running\n", IR_PIN);
}

// Number of words DMA has written (counted from the write address)
static uint32_t write_pos(void) {
    uint32_t a = dma_hw->ch[dma_chan].write_addr;
    return (a - (uint32_t)ring) / 4 % RING;
}

// A complete frame has arrived: decode it and make an event of it
static bool frame_done(ir_event_t *h) {
    int n = frame_n;
    frame_n = 0;
    if (n % 2 == 0) n--;                       // must end on a mark
    if (n < 3) return false;
    if (ir_raw) {
        printf("IR timings (%d):", n);
        for (int i = 0; i < n; i++) printf(" %lu", (unsigned long)ram[i]);
        printf("\n");
    }
    ir_code_t k;
    ir_prot_t p = ir_decode(ram, n, &k);
    uint64_t now = time_us_64();
    bool close_by = now - t_last_frame < REPEAT_US;
    t_last_frame = now;
    if (p == IR_REPEAT) {
        if (!close_by || !latest_code) return false;
        h->code = latest_code; h->repeat = true; h->ram = k;
        return true;
    }
    uint32_t s = ir_signature(&k);
    if (!s) {
        printf("IR: unknown signal (%d timings, first %lu/%lu us). Press j to see all timings.\n",
               n, (unsigned long)ram[0], (unsigned long)ram[1]);
        return false;
    }
    h->code = s;
    h->repeat = close_by && s == latest_code;
    h->ram = k;
    latest_code = s;
    return true;
}

bool ir_read(ir_event_t *h) {
    if (dma_chan < 0) return false;
    uint32_t sp = write_pos();
    uint64_t now = time_us_64();
    while (read_pos != sp) {
        uint32_t v = ring[read_pos];
        read_pos = (read_pos + 1) % RING;
        t_last_data = now;
        bool is_space = (frame_n % 2) == 1;
        if (skip_space) { skip_space = false; continue; }   // the gap before a new frame
        if (is_space && v > GAP_US) {                       // long space: the frame is complete
            if (frame_done(h)) return true;
            continue;
        }
        if (frame_n < FRAME_MAX) ram[frame_n++] = v;
    }
    if (frame_n > 0 && now - t_last_data > QUIET_US) {         // quiet for a while: the frame is complete
        skip_space = true;                                   // the gap comes with the next frame
        return frame_done(h);
    }
    return false;
}
