// Test stub (tests/sim): one thread, so locks and barriers do nothing.
#pragma once
#include <stdint.h>
typedef int spin_lock_t;
#define __dmb() ((void)0)
#define __get_current_exception() 0
#define get_core_num() 1
#define spin_lock_claim_unused(required) 0
#define spin_lock_init(n) ((spin_lock_t *)0)
#define spin_lock_unsafe_blocking(l) ((void)(l))
#define spin_unlock_unsafe(l) ((void)(l))
static inline uint32_t save_and_disable_interrupts(void) { return 0; }
static inline void restore_interrupts(uint32_t s) { (void)s; }
