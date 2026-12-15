/* Stock's byte queue: a buffer, its size, and 16-bit read and write offsets
 * that wrap at the size. One side appends and the other reads; each writes only
 * its own offset. Stock keeps the USB and Nordic MIDI output in two of these.
 * Not a device driver.
 *
 * Stock baseline: a push is taken only while the bytes in use plus the push
 * stay below the size, so one byte always stays free; append and read check
 * nothing. The fill level is read with interrupts masked, and they are unmasked
 * afterwards whatever the caller had.
 */
#ifndef LUMI_QUEUE_H
#define LUMI_QUEUE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *buffer;
    uint16_t size;
    volatile uint16_t read;  /* consumer only */
    volatile uint16_t write; /* producer only */
} lumi_queue;

/* Empty, over size bytes at buffer. */
void lumi_queue_init(lumi_queue *queue, uint8_t *buffer, uint16_t size);

uint16_t lumi_queue_used(const lumi_queue *queue);

#ifdef LUMI_DEVICE
/* The same count, in the caller: reads and writes taken together, as lumi_queue_used() does. */
static inline __attribute__((always_inline)) uint16_t lumi_queue_used_inline(const lumi_queue *queue)
{
    uint16_t read, write, used;

    __asm volatile("cpsid i" ::: "memory");
    read = queue->read;
    write = queue->write;
    __asm volatile("cpsie i" ::: "memory");
    used = (uint16_t)(write - read);
    return (used & 0x8000u) ? (uint16_t)(queue->size + used) : used;
}

/* lumi_queue_init() in the caller. */
static inline __attribute__((always_inline)) void lumi_queue_init_inline(lumi_queue *queue, uint8_t *buffer,
                                                                         uint16_t size)
{
    queue->buffer = buffer;
    queue->size = size;
    queue->read = 0;
    queue->write = 0;
}
#endif

/* 1 when length more bytes still leave one free; 0 for no queue or size 0. */
int lumi_queue_room(const lumi_queue *queue, uint32_t length);

/* Unchecked copies in and out, wrapping at the size. */
void lumi_queue_append(lumi_queue *queue, const uint8_t *data, uint32_t length);
void lumi_queue_read(lumi_queue *queue, uint8_t *data, uint32_t length);

/* Moves the read offset back length bytes, wrapping at the size, when
 * lumi_queue_room grants length; else nothing.
 */
void lumi_queue_unread(lumi_queue *queue, uint32_t length);

/* A short MIDI message as one USB-MIDI event: status >> 4, status, data1,
 * data2. Skipped while held is nonzero or when room for 4 bytes is refused.
 * Returns 1 when queued.
 */
int lumi_queue_push_event(lumi_queue *queue, uint16_t held, uint8_t status, uint8_t data1, uint8_t data2);

/* A SysEx as USB-MIDI events, after a room check for (length + 2) * 4 / 3
 * bytes: code 4 and three bytes while more than three remain, then code 7, 6 or
 * 5 with the last three, two or one, padded with zeros. A length of 1 is queued
 * as 07 F0 <byte> F7. Returns 1 when the room check passed.
 */
int lumi_queue_push_sysex(lumi_queue *queue, const uint8_t *message, uint16_t length);

#ifdef __cplusplus
}
#endif
#endif
