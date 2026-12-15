#include "lumi_sched.h"
#include "lumi_diag.h"
#include "lumi_fix.h"

#include <stddef.h>

const uint32_t lumi_sched_boot_period[LUMI_SCHED_BOOT_TASKS] = {1, 1, 10, 5, 400, 60, 4000, 100, 1000};

void lumi_sched_init(lumi_sched *sched)
{
    unsigned int i;

    for (i = 0; i < LUMI_SCHED_TASKS; ++i) {
        sched->task[i] = NULL;
        sched->context[i] = NULL;
        sched->countdown[i] = 0;
        sched->period[i] = 0;
        sched->direct[i] = 0;
        sched->pending[i] = 0;
#if LUMI_FIX_T27_STATE
        sched->lost[i] = 0;
#endif
    }
    sched->count = 0;
    sched->any = 0;
    sched->delay = 0;
    sched->tick = 0;
}

unsigned int lumi_sched_register(lumi_sched *sched, uint32_t period, lumi_sched_task task, void *context)
{
    uint8_t index = sched->count;

    /* LUMI_FIX_B16: no slot left, nothing registered; the caller gets no slot's index. */
    if (LUMI_FIX_B16 && index >= LUMI_SCHED_TASKS)
        return LUMI_SCHED_TASKS;
    sched->count = (uint8_t)(index + 1);
    sched->task[index] = task;
    sched->context[index] = context;
    sched->period[index] = period;
    sched->countdown[index] = (period >> 1) + 10;
    sched->pending[index] = 0;
    return index;
}

void lumi_sched_tick(lumi_sched *sched)
{
    unsigned int i;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
    uint32_t now = (sched->tick + 1) * 2250u; /* this tick's start, in SysTick's counts */
#endif

    for (i = 0; i < sched->count; ++i) {
        if (--sched->countdown[i] != 0)
            continue;
        sched->countdown[i] = sched->period[i];
        if (sched->direct[i]) {
            sched->task[i](sched->context[i]);
        } else {
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
            if (sched->pending[i])
                LUMI_DIAG_DROP(LUMI_DIAG_SCHED_LOST);
#endif
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
            lumi_diag_sched_mark(i, now);
#endif
#if LUMI_FIX_T27_STATE
            /* LUMI_FIX_T27: the mark holds one period; this one has no run. */
            if (LUMI_FIX_T27 && sched->pending[i])
                sched->lost[i] = sched->lost[i] + 1;
#endif
            sched->pending[i] = 1;
            sched->any = 1;
        }
    }
    if (sched->delay != 0)
        sched->delay = sched->delay - 1;
    sched->tick = sched->tick + 1;
}

int lumi_sched_run_pending(lumi_sched *sched)
{
    unsigned int i, count;

    sched->any = 0;
    /* A task never registers another, so the count holds for the pass. */
#ifdef LUMI_DEVICE
    /* Only a registered task is ever pending, so every slot is looked at, without the bound
     * test, in straight-line code. */
    count = LUMI_SCHED_TASKS;
#pragma clang loop unroll(full)
#else
    count = sched->count;
#endif
    for (i = 0; i < count; ++i) {
        if (sched->pending[i]) {
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
            uint32_t start = lumi_diag_sched_begin(i);
#endif
            /* LUMI_FIX_T9: the mark is cleared before the run, so a period that ends in the
             * run marks the task again and it runs once more, late, in the next pass. */
            if (LUMI_FIX_T9)
                sched->pending[i] = 0;
            sched->task[i](sched->context[i]);
            if (!LUMI_FIX_T9)
                sched->pending[i] = 0;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
            lumi_diag_sched_end(i, start);
#endif
        }
    }
    return 1;
}

/* The pass with nothing pending is only the test. */
int lumi_sched_run(lumi_sched *sched)
{
    if (!sched->any)
        return 0;
    return lumi_sched_run_pending(sched);
}
