/* Typed adapters for stock's nine scheduler tasks, in boot registration order.
 * No module initializers, fallback implementations or state copy-back. The
 * caller must bind each env's pointers/hooks to the same live objects used by
 * boot/IRQs. This dispatch layer does not supply that address bridge, transport
 * route sampling, MIDI callbacks or a concrete application/linker binding. */
#ifndef LUMI_TASKS_H
#define LUMI_TASKS_H

#include "lumi_boot.h"
#include "lumi_buttons.h"
#include "lumi_fix.h"
#include "lumi_lighting.h"
#include "lumi_periodic.h"
#include "lumi_service.h"
#include "lumi_usb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lumi_clock *clock;
    lumi_leds *leds;
    const lumi_leds_env *leds_env;
    lumi_consumer *consumer;
    const lumi_consumer_env *consumer_env;
    lumi_service *service;
    const lumi_service_env *service_env;
    lumi_lighting *lighting;
    const lumi_lighting_env *lighting_env; /* pointer members; scalar inputs below */
    const lumi_periodic_env *periodic_env;
    lumi_config_table *config;
    /* The lighting env's scalar inputs are sampled from these live objects,
     * not frozen when the scheduler table is bound. */
    const lumi_vm *vm;
    const lumi_midi_in *in;
    const lumi_usb *usb;
    const lumi_buttons *buttons;
    /* Required only by the scheduler's void callbacks. Must not return. A
     * returning refusal hook is followed by a spin, never another task. */
    void (*stop)(int status);
} lumi_tasks_binding;

/* Status-returning dispatch, without a refusal hook. caller_s16 is used only
 * by task 4's downward slide. Scalar envs are call-local views; every module
 * still changes its caller-bound live state synchronously. INVALID for a bad
 * task index or missing top-level inputs, without effects for that task. */
int lumi_tasks_run(const lumi_tasks_binding *binding, unsigned int task, uint32_t caller_s16);

void lumi_task_clock(void *context);
void lumi_task_leds(void *context);
void lumi_task_keys(void *context);
void lumi_task_service(void *context);
/* ARM-only capture shim: samples the inherited s16 before compiled C can use
 * it, then dispatches task 4. Host fixtures must provide their own explicit
 * capture seam; there is deliberately no fake/default s16 value here. */
void lumi_task_lighting(void *context);
void lumi_task_sides(void *context);
void lumi_task_poll(void *context);
void lumi_task_tempo(void *context);
void lumi_task_heartbeat(void *context);

#if LUMI_FIX_LAST_RESORT
/* The last resort (docs/fixes/r1.md): how many runs each task, in registration order, has
 * skipped since the start for a status that was not OK; it stays at LUMI_TASKS_SKIPS, and
 * the run after that stops the application. The LED, key and service tasks stop at once and
 * keep 0. No message reads it: a debugger does, at the symbol's address in the map. */
#define LUMI_TASKS_SKIPS 3
extern uint8_t lumi_tasks_skipped[LUMI_SCHED_BOOT_TASKS];
#endif

/* For a const lumi_boot_task[9] in flash. No run-time registration/init pass.
 * The existing lumi_boot_late registers these with stock's periods/direct bit. */
#define LUMI_TASKS_ENTRIES(binding) \
    {lumi_task_clock, (void *)(binding)}, {lumi_task_leds, (void *)(binding)}, \
    {lumi_task_keys, (void *)(binding)}, {lumi_task_service, (void *)(binding)}, \
    {lumi_task_lighting, (void *)(binding)}, {lumi_task_sides, (void *)(binding)}, \
    {lumi_task_poll, (void *)(binding)}, {lumi_task_tempo, (void *)(binding)}, \
    {lumi_task_heartbeat, (void *)(binding)}

#ifdef __cplusplus
}
#endif
#endif
