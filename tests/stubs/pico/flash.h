#pragma once
#include "pico/stdlib.h"
int flash_safe_execute(void (*func)(void *), void *param, uint32_t enter_exit_timeout_ms);
