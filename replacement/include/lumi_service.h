/* Stock's 2 kHz service task, task 3 (0x0802D3D4; docs/STM32_CONTRACT.md
 * section 22). It alternates on a phase byte: phase A counts the ms tick and
 * gives the internal MIDI clock its pulse when due; phase B services the USB.
 * Then, on every call: the Nordic link's input when more than 3 bytes wait in
 * its receive ring, TIM4's count reset (its set-up on the first call), the VM
 * part (lumi_vm_task) and the phase toggle.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, T series):
 * - The ms tick counts phase-A calls, one per two calls of the task: a call
 *   the scheduler loses (T9) costs it half a millisecond and swaps the phases.
 * - TIM4's update interrupt is enabled in TIM4 and given a priority, its
 *   pending bit cleared, but it is never enabled in the NVIC.
 *
 * Held fix LUMI_FIX_T27 (docs/fixes/sched-1.md): phase A also counts a ms for
 * every two periods of the task that the scheduler lost, so the tick follows
 * the periods that ended, not the calls made. The phases alternate call by
 * call as stock's.
 *
 * A failed status, a hook's, stops the task there with the work so far kept:
 * the phase is not toggled. LUMI_KEYS_INVALID for a NULL pointer, with
 * nothing done.
 */
#ifndef LUMI_SERVICE_H
#define LUMI_SERVICE_H

#include "lumi_clock.h"
#include "lumi_fix.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_SERVICE_TIM4_CR1 0x40000800u
#define LUMI_SERVICE_TIM4_DIER 0x4000080Cu
#define LUMI_SERVICE_TIM4_CNT 0x40000824u
#define LUMI_SERVICE_TIM4_PSC 0x40000828u
#define LUMI_SERVICE_NVIC_ICPR0 0xE000E280u
#define LUMI_SERVICE_NVIC_IPR30 0xE000E41Eu /* TIM4's priority byte */

/* Every register access the task makes: 32-bit, but the priority byte. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*write_byte)(void *context, uint32_t address, uint8_t value);
} lumi_service_bus;

typedef struct {
    uint32_t tick;     /* 0x200102F8: ms, counted in phase A */
    uint8_t phase;     /* 0x20011C64: 0 phase A, else phase B */
    uint8_t timer_set; /* 0x20011C66: TIM4 is set up */
#if LUMI_FIX_T27_STATE
    uint8_t lost_half;  /* not stock's: a lost call not yet counted, half a ms */
    uint32_t lost_seen; /* not stock's: the scheduler's count at the last phase A */
#endif
} lumi_service;

/* What stock calls that lives elsewhere. Each returns a LUMI_KEYS_* status;
 * tick is the task's, after phase A's count.
 */
typedef struct {
    void *context;
    /* Phase B (stock 0x0802D3E8..0x0802D4E6): the SOF age, the USB
     * endpoints, the USB word and the USB state's message to the Nordic. */
    int (*usb)(void *context);
    /* Stock's callback 0x08029060 (from .data, never changed):
     * lumi_midi_in_nordic on the receive ring. */
    int (*nordic)(void *context, uint32_t tick);
    /* Stock 0x0802D530 on: lumi_vm_task. */
    int (*vm)(void *context, uint32_t tick);
} lumi_service_hooks;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    lumi_clock *clock;              /* through the pointer 0x200119F8 */
    const lumi_event_queue *events; /* the clock's pulse queues there */
    lumi_queue *nordic;             /* the Nordic link's receive ring (0x20000A58) */
    const uint8_t *nordic_enabled;  /* 0x20000074: boot sets it once SPI runs */
    const lumi_service_bus *bus;    /* TIM4 and the NVIC */
    const lumi_service_hooks *hooks;
#if LUMI_FIX_T27_STATE
    const volatile uint32_t *lost;  /* the scheduler's count of this task's lost periods */
#endif
} lumi_service_env;

/* Stock's boot state: all 0. */
void lumi_service_init(lumi_service *service);

int lumi_service_task(lumi_service *service, const lumi_service_env *env);

#ifdef __cplusplus
}
#endif

#endif
