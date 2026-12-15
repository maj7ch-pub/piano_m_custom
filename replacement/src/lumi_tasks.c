#include "lumi_tasks.h"

#include <stddef.h>

#include "lumi_checks.h"

/* Stock's program-prepared word, at program object +0x1F54. Read as bytes:
 * lumi_vm's image is not guaranteed to have word alignment on a host. */
static uint32_t program(const lumi_vm *vm)
{
    const uint8_t *p = vm->image + 0x1F54;

    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Each task's body, for a binding that is not NULL. lumi_tasks_run() selects them; the
 * task entry points below call them directly, so a task does not pay for the frame of
 * the one switch that holds every task's locals. */
static inline int run_clock(const lumi_tasks_binding *b)
{
    LUMI_REQUIRE(b->clock != NULL, LUMI_KEYS_INVALID);
#ifdef LUMI_DEVICE
    ++b->clock->ticks; /* lumi_clock_tick(), in line */
#else
    lumi_clock_tick(b->clock);
#endif
    return LUMI_KEYS_OK;
}

static int run_keys(const lumi_tasks_binding *b)
{
    lumi_consumer_env consumer;

    LUMI_REQUIRE(b->service != NULL && b->consumer_env != NULL, LUMI_KEYS_INVALID);
    consumer = *b->consumer_env;
    consumer.tick = b->service->tick;
    return lumi_consumer_task(b->consumer, &consumer);
}

static int run_lighting(const lumi_tasks_binding *b, uint32_t caller_s16)
{
    lumi_lighting_env lighting;

    LUMI_REQUIRE(b->lighting_env != NULL && b->service != NULL && b->vm != NULL && b->in != NULL &&
                     b->usb != NULL && b->buttons != NULL,
                 LUMI_KEYS_INVALID);
    lighting = *b->lighting_env;
    lighting.scale_leds = b->vm->scale_leds;
    lighting.state71 = b->in->state71;
    lighting.saving = b->in->saving;
    lighting.mode = b->in->mode;
    lighting.program = program(b->vm);
    lighting.nordic_state = b->buttons->down[0];
    lighting.usb_state = b->usb->state;
    lighting.usb_mode = b->in->usb_mode;
    lighting.usb_cluster = b->in->usb_cluster;
    lighting.tick = b->service->tick;
    lighting.caller_s16 = caller_s16;
    return lumi_lighting_task(b->lighting, &lighting);
}

static int run_tempo(const lumi_tasks_binding *b)
{
    LUMI_REQUIRE(b->clock != NULL && b->config != NULL, LUMI_KEYS_INVALID);
    lumi_clock_tempo(b->clock, b->config);
    return LUMI_KEYS_OK;
}

int lumi_tasks_run(const lumi_tasks_binding *b, unsigned int task, uint32_t caller_s16)
{
    if (b == NULL)
        return LUMI_KEYS_INVALID;
    switch (task) {
    case 0:
        return run_clock(b);
    case 1:
        return lumi_leds_task(b->leds, b->leds_env);
    case 2:
        return run_keys(b);
    case 3:
        return lumi_service_task(b->service, b->service_env);
    case 4:
        return run_lighting(b, caller_s16);
    case 5:
        return lumi_periodic_sides(b->periodic_env);
    case 6:
        return lumi_periodic_poll(b->periodic_env);
    case 7:
        return run_tempo(b);
    case 8:
        return lumi_periodic_heartbeat(b->periodic_env);
    default:
        return LUMI_KEYS_INVALID;
    }
}

/* A task that did not return OK stops the application and never returns. */
__attribute__((noinline, noreturn)) static void fail(const lumi_tasks_binding *b, int status)
{
    if (b != NULL && b->stop != NULL)
        b->stop(status);
    for (;;)
        ;
}

#if LUMI_FIX_LAST_RESORT
uint8_t lumi_tasks_skipped[LUMI_SCHED_BOOT_TASKS];

/* The last resort (docs/fixes/r1.md), for a task that has left nothing half done when it
 * returns its status and builds its work anew each run: the run is skipped and counted, and
 * the task's next period comes as usual. After LUMI_TASKS_SKIPS such runs the fault is taken
 * to persist, and the task stops as stock's does: the heartbeat ends with the main loop and
 * the Nordic switches the STM32 off and on, at least 3 s later. */
__attribute__((noinline, cold)) static void skip(const lumi_tasks_binding *b, int status, unsigned int task)
{
#ifndef LUMI_DEVICE
    if (b == NULL || b->stop == NULL)
        fail(b, status);
#endif
    if (lumi_tasks_skipped[task] >= LUMI_TASKS_SKIPS)
        fail(b, status);
    ++lumi_tasks_skipped[task];
}
#define SKIP(task) skip(b, status, task)
#else
#define SKIP(task) fail(b, status)
#endif
#define STOP fail(b, status)

/* A task runs only with a binding that has stop(); anything else is INVALID. */
#ifdef LUMI_DEVICE
/* On the device the binding is the static one, with its stop(). */
#define TASK(name, call, failed)               \
    void name(void *context)                   \
    {                                          \
        const lumi_tasks_binding *b = context; \
        int status = (call);                   \
                                               \
        if (status != LUMI_KEYS_OK)            \
            failed;                            \
    }
#else
#define TASK(name, call, failed)               \
    void name(void *context)                   \
    {                                          \
        const lumi_tasks_binding *b = context; \
        int status = LUMI_KEYS_INVALID;        \
                                               \
        if (b != NULL && b->stop != NULL)      \
            status = (call);                   \
        if (status != LUMI_KEYS_OK)            \
            failed;                            \
    }
#endif

TASK(lumi_task_clock, run_clock(b), SKIP(0))
#ifdef LUMI_DEVICE
/* The idle pass, as stock's: nothing to do until the last frame is done. */
TASK(lumi_task_leds, b->leds->done ? lumi_leds_task(b->leds, b->leds_env) : LUMI_KEYS_OK, STOP)
#else
TASK(lumi_task_leds, lumi_leds_task(b->leds, b->leds_env), STOP)
#endif
TASK(lumi_task_keys, run_keys(b), STOP)
TASK(lumi_task_service, lumi_service_task(b->service, b->service_env), STOP)
TASK(lumi_task_sides, lumi_periodic_sides(b->periodic_env), SKIP(5))
TASK(lumi_task_poll, lumi_periodic_poll(b->periodic_env), SKIP(6))
TASK(lumi_task_tempo, run_tempo(b), SKIP(7))
TASK(lumi_task_heartbeat, lumi_periodic_heartbeat(b->periodic_env), SKIP(8))

/* This symbol is the assembly shim's destination, not a weak test service. */
void lumi_tasks_lighting_dispatch(void *context, uint32_t caller_s16)
{
    const lumi_tasks_binding *b = context;
    int status = LUMI_KEYS_INVALID;

    if (b != NULL && b->stop != NULL)
        status = run_lighting(b, caller_s16);
    if (status != LUMI_KEYS_OK)
        SKIP(4);
}

#if defined(__arm__) || defined(__thumb__)
__attribute__((naked)) void lumi_task_lighting(void *context)
{
    __asm volatile(".fpu fpv4-sp-d16\n"
                   "vmov r1, s16\n"
                   "b lumi_tasks_lighting_dispatch\n");
}
#endif
