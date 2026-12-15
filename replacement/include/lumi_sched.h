/* Stock's task scheduler (docs/STM32_CONTRACT.md section 22). Boot registers
 * each task with a period in 10 kHz ticks, and the SysTick handler counts them
 * down. A direct task runs inside the handler; any other is marked pending and
 * runs from the main loop.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, T series):
 * - A task's first period is period/2 + 10 ticks; later ones are the period.
 * - The main loop clears a task's mark after the task returns, so a period
 *   that ends while the task runs is lost.
 * - After a pass the main loop waits for the next interrupt, even when a task
 *   was marked during the pass.
 *
 * Held fixes (docs/fixes/sched-1.md): LUMI_FIX_T9 clears the mark before the
 * task runs, so a period that ends in the run is run late; LUMI_FIX_T10
 * (lumi_boot_main_loop) makes another pass at once when a task was marked
 * during the pass; LUMI_FIX_T27 counts, per task, the periods that ended with
 * the mark still set, for task 3's ms tick (lumi_service).
 */
#ifndef LUMI_SCHED_H
#define LUMI_SCHED_H

#include <stdint.h>

#include "lumi_fix.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_SCHED_TASKS 10     /* stock's table size */
#define LUMI_SCHED_BOOT_TASKS 9 /* the tasks stock's boot registers */

/* The periods stock's boot registers (0x08020FEC..0x0802103C), in its order:
 * 0x08028270 (direct), 0x08022544, 0x080262C0, 0x0802D3D4, 0x08023AD4,
 * 0x080227BC, 0x080291E8, 0x08028DB4, 0x08029130.
 */
extern const uint32_t lumi_sched_boot_period[LUMI_SCHED_BOOT_TASKS];

typedef void (*lumi_sched_task)(void *context);

/* Stock's tables by task index. pending, any, delay and tick change in the
 * SysTick handler while the main loop runs.
 */
typedef struct {
    lumi_sched_task task[LUMI_SCHED_TASKS];     /* 0x2000675C */
    void *context[LUMI_SCHED_TASKS];
    uint32_t countdown[LUMI_SCHED_TASKS];       /* 0x20001274 */
    uint32_t period[LUMI_SCHED_TASKS];          /* 0x200013B4 */
    uint8_t direct[LUMI_SCHED_TASKS];           /* 0x200013DC: runs in the handler */
    volatile uint8_t pending[LUMI_SCHED_TASKS]; /* 0x2000129C */
    uint8_t count;                              /* 0x20006785 */
    volatile uint8_t any;                       /* 0x20006788: some task is pending */
    volatile uint32_t delay;                    /* 0x20006758: boot's wait, counted down to 0 */
    volatile uint32_t tick;                     /* 0x20010478: 10 kHz ticks */
#if LUMI_FIX_T27_STATE
    volatile uint32_t lost[LUMI_SCHED_TASKS];   /* not stock's: periods that ended with the mark set */
#endif
} lumi_sched;

/* Stock's state before boot registers: no task (0x080207F2), the rest 0 as
 * stock's .bss.
 */
void lumi_sched_init(lumi_sched *sched);

/* Stock 0x08021360: the next index, its countdown period/2 + 10, not pending.
 * Not direct: stock's caller sets direct[index]. Like stock's, it checks no
 * capacity; the caller registers at most LUMI_SCHED_TASKS. LUMI_FIX_B16:
 * with every slot taken it registers nothing and returns LUMI_SCHED_TASKS.
 */
unsigned int lumi_sched_register(lumi_sched *sched, uint32_t period, lumi_sched_task task, void *context);

/* Stock's SysTick handler 0x080213A4. */
void lumi_sched_tick(lumi_sched *sched);

/* One pass of stock's main loop (0x08021140) up to its WFI. When some task is
 * pending: clears that, then runs each pending task in index order and clears
 * its mark after it returns; 1. Else 0. Either way the caller waits for an
 * interrupt next.
 */
int lumi_sched_run(lumi_sched *sched);

/* lumi_sched_run past its test of any: the main loop makes that test itself. */
int lumi_sched_run_pending(lumi_sched *sched);

#ifdef __cplusplus
}
#endif

#endif
