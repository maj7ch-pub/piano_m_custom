/* Single-producer, single-consumer byte queue shared by one interrupt handler
 * and the main loop. Each side writes only its own index. Not a device driver.
 */
#ifndef LUMI_RING_H
#define LUMI_RING_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *storage;
    uint32_t capacity;      /* a power of two */
    volatile uint32_t head; /* bytes ever written; producer only */
    volatile uint32_t tail; /* bytes ever read; consumer only */
} lumi_ring;

/* Returns 1, or 0 when capacity is not a nonzero power of two. */
int lumi_ring_init(lumi_ring *ring, uint8_t *storage, uint32_t capacity);

uint32_t lumi_ring_used(const lumi_ring *ring);

/* Producer: writes all bytes and returns 1, or writes nothing and returns 0. */
int lumi_ring_put(lumi_ring *ring, const uint8_t *data, uint32_t length);

/* Consumer: copies up to length bytes and returns the number copied. */
uint32_t lumi_ring_get(lumi_ring *ring, uint8_t *data, uint32_t length);

#ifdef __cplusplus
}
#endif
#endif
