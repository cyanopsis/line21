// Included first in the firmware's modules, where printf is sim_printf (sim.c): to stdout and to the Line21 log.
#pragma once
int sim_printf(const char *fmt, ...) __attribute__((format(__printf__, 1, 2)));
#define printf(...) sim_printf(__VA_ARGS__)
