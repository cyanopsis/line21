// Test stub (tests/): the few Pico SDK names that files.c and settings.c use, on a computer.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "flash_sim.h"
#define PICO_OK 0
#define PICO_ERROR_TIMEOUT (-1)
#define PICO_FLASH_SIZE_BYTES (4u * 1024u * 1024u)
uint64_t time_us_64(void);
