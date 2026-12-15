#include "lumi_ring.h"

#include <stdatomic.h>
#include <stddef.h>

int lumi_ring_init(lumi_ring *ring, uint8_t *storage, uint32_t capacity)
{
    if (ring == NULL || storage == NULL || capacity == 0 ||
        (capacity & (capacity - 1)) != 0)
        return 0;
    ring->storage = storage;
    ring->capacity = capacity;
    ring->head = 0;
    ring->tail = 0;
    return 1;
}

uint32_t lumi_ring_used(const lumi_ring *ring)
{
    return ring->head - ring->tail;
}

int lumi_ring_put(lumi_ring *ring, const uint8_t *data, uint32_t length)
{
    uint32_t head = ring->head, i;

    if (length > ring->capacity - (head - ring->tail))
        return 0;
    for (i = 0; i < length; ++i)
        ring->storage[(head + i) & (ring->capacity - 1)] = data[i];
    /* The interrupt on the other side must see the bytes before the new head. */
    atomic_signal_fence(memory_order_release);
    ring->head = head + length;
    return 1;
}

uint32_t lumi_ring_get(lumi_ring *ring, uint8_t *data, uint32_t length)
{
    uint32_t tail = ring->tail, used = ring->head - tail, i;

    atomic_signal_fence(memory_order_acquire);
    if (length > used)
        length = used;
    for (i = 0; i < length; ++i)
        data[i] = ring->storage[(tail + i) & (ring->capacity - 1)];
    atomic_signal_fence(memory_order_release);
    ring->tail = tail + length;
    return length;
}
