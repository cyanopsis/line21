// Test stub (tests/sim): the stdio driver behind the Line21 log's copy of the Serial Monitor.
#pragma once
#include <stdbool.h>
typedef struct stdio_driver { void (*out_chars)(const char *buf, int len); struct stdio_driver *next; } stdio_driver_t;
void stdio_set_driver_enabled(stdio_driver_t *driver, bool enabled);
