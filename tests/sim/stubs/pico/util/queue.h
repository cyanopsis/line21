// Test stub (tests/sim): the SDK's queue as a plain ring (the simulator has one thread).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint8_t *data; unsigned size, count, head, tail; } queue_t;
static inline void queue_init(queue_t *q, unsigned size, unsigned count) {
    q->data = malloc((size_t)size * count); q->size = size; q->count = count; q->head = q->tail = 0;
}
static inline bool queue_try_add(queue_t *q, const void *item) {
    if (q->head - q->tail >= q->count) return false;
    memcpy(q->data + (size_t)(q->head++ % q->count) * q->size, item, q->size);
    return true;
}
static inline bool queue_try_remove(queue_t *q, void *item) {
    if (q->head == q->tail) return false;
    memcpy(item, q->data + (size_t)(q->tail++ % q->count) * q->size, q->size);
    return true;
}
static inline bool queue_is_empty(queue_t *q) { return q->head == q->tail; }
