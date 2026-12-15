/* Stock's small periodic senders (docs/STM32_CONTRACT.md section 22), each a
 * scheduler task of its own:
 * - task 5 (0x080227BC, every 6 ms): while the 0x71 state is set, the 48
 *   decoded sides, as the key task left them, to the router as one ROLI
 *   SysEx 71 40;
 * - task 6 (0x080291E8, every 400 ms): 78 3C 2D to the Nordic link, which
 *   asks for its mode, then 51 with the USB state;
 * - task 8 (0x08029130, every 100 ms): the heartbeat 50 to the Nordic link.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, T series):
 * - Task 5 converts each side as VCVT.U32.F32 does (toward zero, negatives and
 *   NaN to 0, saturating) and sends bits 7-14 and bits 0-6 as two bytes. The
 *   first is not masked to 7 bits: a side of 16384 or more puts a byte with
 *   bit 7 set inside the SysEx, and bits above 14 are lost.
 * - Any nonzero 0x71 state streams, 1 to 5 alike.
 * - The Nordic link's messages are queued whether the link runs or not; one
 *   the ring has no room for is dropped, and the task goes on.
 *
 * A failed status, a hook's, stops the task there with the work so far kept.
 * LUMI_KEYS_INVALID for a NULL pointer the task uses, with nothing done.
 */
#ifndef LUMI_PERIODIC_H
#define LUMI_PERIODIC_H

#include "lumi_keys.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Task 5's message: header, 48 sides of two bytes, F7. */
#define LUMI_PERIODIC_SIDES_LENGTH 104u

/* What stock calls that lives elsewhere. Each returns a LUMI_KEYS_* status. */
typedef struct {
    void *context;
    /* Stock's router 0x0802AA4C. */
    int (*send)(void *context, const uint8_t *message, uint16_t length);
    /* Stock 0x080229CC: 1 when the USB is active (the MIDI IN endpoint
     * enabled and the start-of-frame age at most 9), else 0. */
    int (*usb_active)(void *context, uint8_t *active);
} lumi_periodic_hooks;

/* What the tasks read and change. Each task checks the fields it uses. */
typedef struct {
    const uint8_t *state71;        /* 0x2000FA5A: lumi_midi_in's 0x71 state */
    const lumi_sensor_pair *pairs; /* 0x20004448: lumi_consumer's copy */
    lumi_queue *nordic;            /* the Nordic link's send ring, through 0x2000006C */
    const lumi_periodic_hooks *hooks;
} lumi_periodic_env;

/* Task 5: state71, pairs, hooks. */
int lumi_periodic_sides(const lumi_periodic_env *env);

/* Task 6: nordic, hooks. */
int lumi_periodic_poll(const lumi_periodic_env *env);

/* Task 8: nordic. */
int lumi_periodic_heartbeat(const lumi_periodic_env *env);

#ifdef __cplusplus
}
#endif

#endif
