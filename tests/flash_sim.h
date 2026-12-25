// Flash simulator for the tests.
// The 4 MB flash lives in RAM. XIP_BASE is placed so that the firmware's FLASH_DATA_BASE (XIP_BASE + 4 MB) points
// at it. Like NOR flash: an erase sets a 4 kB sector to 0xFF, a program can only clear bits, in 256-byte pages.
// Power loss: sim_cut_at = n cuts the power during the n-th operation (a sector erase or a page program, counted
// from 0 after sim_reset_counts). That operation is left half done (bits at random) and the test jumps back to
// sim_power (setjmp) as if the box had restarted. sim_fail_at = n makes the n-th flash_safe_execute fail instead
// (core 0 did not pause), without touching the flash.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <setjmp.h>
#define SIM_FLASH_SIZE (4u * 1024u * 1024u)
extern uint8_t sim_flash[SIM_FLASH_SIZE];
#define XIP_BASE ((uintptr_t)sim_flash - SIM_FLASH_SIZE)
extern long sim_ops, sim_runs, sim_cut_at, sim_fail_at;
extern jmp_buf sim_power;
void sim_reset_counts(void);
void sim_seed(uint32_t seed);
uint32_t sim_rand(void);
