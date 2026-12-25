// Flash simulator for the tests: see flash_sim.h.
#include <string.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "pico/flash.h"
#include "pico/rand.h"
#include "hardware/flash.h"
#include "hardware/structs/qmi.h"

uint8_t sim_flash[SIM_FLASH_SIZE];
long sim_ops, sim_runs, sim_cut_at = -1, sim_fail_at = -1;
jmp_buf sim_power;
qmi_hw_t qmi_hw_sim;
static uint32_t rng = 1;
static uint64_t now_us;

void sim_seed(uint32_t seed) { rng = seed ? seed : 1; }
uint32_t sim_rand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
uint32_t get_rand_32(void) { return sim_rand(); }
uint64_t time_us_64(void) { return now_us += 1000; }
void sim_reset_counts(void) { sim_ops = 0; sim_runs = 0; }

static void cut(void) { longjmp(sim_power, 1); }

void flash_range_erase(uint32_t offs, size_t count) {
    if (offs % FLASH_SECTOR_SIZE || count % FLASH_SECTOR_SIZE || offs + count > SIM_FLASH_SIZE) { fprintf(stderr, "SIM: bad erase %u %zu\n", offs, count); abort(); }
    for (size_t s = 0; s < count; s += FLASH_SECTOR_SIZE) {
        uint8_t *p = sim_flash + offs + s;
        if (sim_ops++ == sim_cut_at) {                // half erased: some bits already set to 1
            for (size_t i = 0; i < FLASH_SECTOR_SIZE; i++) p[i] |= (uint8_t)sim_rand();
            cut();
        }
        memset(p, 0xFF, FLASH_SECTOR_SIZE);
    }
}

void flash_range_program(uint32_t offs, const uint8_t *data, size_t count) {
    if (offs % FLASH_PAGE_SIZE || count % FLASH_PAGE_SIZE || offs + count > SIM_FLASH_SIZE) { fprintf(stderr, "SIM: bad program %u %zu\n", offs, count); abort(); }
    for (size_t s = 0; s < count; s += FLASH_PAGE_SIZE) {
        uint8_t *p = sim_flash + offs + s;
        if (sim_ops++ == sim_cut_at) {                // half programmed: some of the bits to clear are cleared
            for (size_t i = 0; i < FLASH_PAGE_SIZE; i++) p[i] &= (uint8_t)(data[s + i] | sim_rand());
            cut();
        }
        for (size_t i = 0; i < FLASH_PAGE_SIZE; i++) p[i] &= data[s + i];   // NOR: a program only clears bits
    }
}

int flash_safe_execute(void (*func)(void *), void *param, uint32_t timeout_ms) {
    (void)timeout_ms;
    if (sim_runs++ == sim_fail_at) return PICO_ERROR_TIMEOUT;
    func(param);
    return PICO_OK;
}
