#include "lumi_queue.h"
#include "lumi_fix.h"
#include "lumi_pace.h"

#include <stdatomic.h>
#include <stddef.h>

void lumi_queue_init(lumi_queue *queue, uint8_t *buffer, uint16_t size)
{
    queue->buffer = buffer;
    queue->size = size;
    queue->read = 0;
    queue->write = 0;
}

static inline __attribute__((always_inline)) uint16_t used(const lumi_queue *queue)
{
    uint16_t read, write, used;

#if defined(__arm__)
    __asm volatile("cpsid i" ::: "memory");
#endif
    read = queue->read;
    write = queue->write;
#if defined(__arm__)
    __asm volatile("cpsie i" ::: "memory");
#endif
    used = (uint16_t)(write - read);
    if (used & 0x8000u) {
        LUMI_PACE(q_used_wrap);
        return (uint16_t)(queue->size + used);
    }
    LUMI_PACE(q_used_linear);
    return used;
}

static inline __attribute__((always_inline)) int room(const lumi_queue *queue, uint32_t length)
{
    if (queue == NULL || queue->size == 0)
        return 0;
    return (int32_t)(used(queue) + length) < (int32_t)queue->size;
}

uint16_t lumi_queue_used(const lumi_queue *queue)
{
    return used(queue);
}

int lumi_queue_room(const lumi_queue *queue, uint32_t length)
{
    return room(queue, length);
}

void lumi_queue_append(lumi_queue *queue, const uint8_t *data, uint32_t length)
{
    uint16_t size = queue->size, write;
    const uint8_t *end = data + length;

    while (data != end) {
        write = queue->write;
        queue->buffer[write] = *data++;
        write = (uint16_t)(write + 1);
        /* The reader must see the byte before the new offset. */
        atomic_signal_fence(memory_order_release);
        queue->write = write < size ? write : 0;
    }
}

void lumi_queue_read(lumi_queue *queue, uint8_t *data, uint32_t length)
{
    uint16_t size = queue->size, read;
    uint8_t *end = data + length;

    atomic_signal_fence(memory_order_acquire);
    while (data != end) {
        read = queue->read;
        *data++ = queue->buffer[read];
        read = (uint16_t)(read + 1);
        atomic_signal_fence(memory_order_release);
        queue->read = read < size ? read : 0;
    }
}

void lumi_queue_unread(lumi_queue *queue, uint32_t length)
{
    uint16_t read;

    if (!lumi_queue_room(queue, length))
        return;
    read = (uint16_t)(queue->read - length);
    if (read >= queue->size)
        read = (uint16_t)(read + queue->size);
    queue->read = read;
}

static __attribute__((noinline)) void put(lumi_queue *queue, uint8_t byte)
{
    uint16_t size = queue->size, write = queue->write;

    /* The existing append algorithm specialized to its single-byte caller.
     * The byte still becomes visible before the published write offset.
     */
    queue->buffer[write] = byte;
    write = (uint16_t)(write + 1);
    atomic_signal_fence(memory_order_release);
    if (write < size) {
        LUMI_PACE(q_put_linear);
        queue->write = write;
    } else {
        LUMI_PACE(q_put_wrap);
        queue->write = 0;
    }
}

int lumi_queue_push_event(lumi_queue *queue, uint16_t held, uint8_t status, uint8_t data1, uint8_t data2)
{
    uint8_t event[4];

    LUMI_PACE(qe_common);
    if (held != 0 || !lumi_queue_room(queue, 4))
        return 0;
    event[0] = (uint8_t)(status >> 4);
    event[1] = status;
    event[2] = data1;
    event[3] = data2;
    lumi_queue_append(queue, event, 4);
    LUMI_PACE(qe_sent);
    return 1;
}

int lumi_queue_push_sysex(lumi_queue *queue, const uint8_t *message, uint16_t length)
{
    /* Stock counts down a signed 16-bit length: from 0x8000 up nothing is queued. */
    int32_t left = (length & 0x8000u) ? (int32_t)length - 0x10000 : (int32_t)length;

    LUMI_PACE(q_sysex_begin);
    if (!room(queue, ((uint32_t)length + 2) * 4 / 3 & 0xFFFFu)) {
        LUMI_PACE(q_sysex_refused);
        return 0;
    }
    if (left <= 0) {
        LUMI_PACE(q_sysex_empty);
        return 1;
    }
    if (length == 1) {
        /* O9: the router's lone F0, which stock queues as F0 F0 F7. Fixed: nothing. */
        if (LUMI_FIX_O9)
            return 1;
        LUMI_PACE(q_sysex_single);
        put(queue, 7);
        put(queue, 0xF0);
        put(queue, message[0]);
        put(queue, 0xF7);
        return 1;
    }
    for (; left > 3; left -= 3, message += 3) {
        LUMI_PACE(q_sysex_chunk);
        put(queue, 4);
        lumi_queue_append(queue, message, 3);
    }
    if (left == 3) {
        LUMI_PACE(q_sysex_three);
        put(queue, 7);
        lumi_queue_append(queue, message, 3);
    } else if (left == 2) {
        LUMI_PACE(q_sysex_two);
        put(queue, 6);
        lumi_queue_append(queue, message, 2);
        put(queue, 0);
    } else if (left == 1) {
        LUMI_PACE(q_sysex_one);
        put(queue, 5);
        put(queue, message[0]);
        put(queue, 0);
        put(queue, 0);
    }
    return 1;
}
