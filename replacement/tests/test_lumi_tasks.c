/* Dispatch boundary ONLY: module bodies are scripted. The live frame tests
 * and each module's stock/native comparison are separate evidence. */
#include "lumi_tasks.h"

#include <stddef.h>

#if defined(LUMI_TASKS_ARM_FIXTURE)
volatile unsigned int fixture_failures;
#define assert(x) do { if (!(x)) ++fixture_failures; } while (0)
#else
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
static jmp_buf stopped;
#endif

static lumi_clock clock_state;
static lumi_leds leds;
static const lumi_leds_env leds_env = {0};
static lumi_consumer consumer;
static const lumi_consumer_env consumer_env = {.tick = 0xDEADBEEFu};
static lumi_service service;
static const lumi_service_env service_env = {0};
static lumi_lighting lighting;
static const lumi_lighting_env lighting_env = {.tick = 0xDEADBEEFu, .caller_s16 = 0xDEADBEEFu};
static const lumi_periodic_env periodic_env = {0};
static lumi_config_table config;
static lumi_vm vm;
static lumi_midi_in in;
static lumi_usb usb;
static lumi_buttons buttons;
static unsigned int selected, calls, seen[32];
static int answer;
static volatile uint32_t expected_s16 = 0x12345678u;

static int record(unsigned int task)
{
    assert(selected == task);
    seen[calls++] = task;
    return answer;
}

void lumi_clock_tick(lumi_clock *c)
{
    assert(c == &clock_state);
    (void)record(0);
    ++c->ticks;
}

int lumi_leds_task(lumi_leds *state, const lumi_leds_env *env)
{
    assert(state == &leds && env == &leds_env);
    return record(1);
}

int lumi_consumer_task(lumi_consumer *state, const lumi_consumer_env *env)
{
    assert(state == &consumer && env != &consumer_env && env->tick == service.tick);
    assert(env->scan == consumer_env.scan && env->sides == consumer_env.sides && env->hooks == consumer_env.hooks);
    ++state->frames;
    return record(2);
}

int lumi_service_task(lumi_service *state, const lumi_service_env *env)
{
    assert(state == &service && env == &service_env);
    ++state->tick;
    return record(3);
}

int lumi_lighting_task(lumi_lighting *state, const lumi_lighting_env *env)
{
    assert(state == &lighting && env != &lighting_env && env->tick == service.tick);
    assert(env->leds == lighting_env.leds && env->config == lighting_env.config && env->keys == lighting_env.keys);
    assert(env->brightness == lighting_env.brightness && env->activity == lighting_env.activity);
    assert(env->scale_leds == vm.scale_leds && env->state71 == in.state71 && env->saving == in.saving);
    assert(env->mode == in.mode && env->program == 0x87654321u);
    assert(env->nordic_state == buttons.down[0] && env->usb_state == usb.state);
    assert(env->usb_mode == in.usb_mode && env->usb_cluster == in.usb_cluster);
    assert(env->caller_s16 == expected_s16);
    return record(4);
}

int lumi_periodic_sides(const lumi_periodic_env *env)
{
    assert(env == &periodic_env);
    return record(5);
}

int lumi_periodic_poll(const lumi_periodic_env *env)
{
    assert(env == &periodic_env);
    return record(6);
}

void lumi_clock_tempo(lumi_clock *c, lumi_config_table *table)
{
    assert(c == &clock_state && table == &config);
    (void)record(7);
}

int lumi_periodic_heartbeat(const lumi_periodic_env *env)
{
    assert(env == &periodic_env);
    return record(8);
}

static void stop(int status)
{
    assert(status == LUMI_KEYS_NUMERIC);
#if !defined(LUMI_TASKS_ARM_FIXTURE)
    longjmp(stopped, 1);
#endif
}

static const lumi_tasks_binding binding = {
    &clock_state, &leds, &leds_env, &consumer, &consumer_env, &service, &service_env,
    &lighting, &lighting_env, &periodic_env, &config, &vm, &in, &usb, &buttons, stop
};
static const lumi_boot_task tasks[LUMI_SCHED_BOOT_TASKS] = {LUMI_TASKS_ENTRIES(&binding)};
#if defined(LUMI_TASKS_ARM_FIXTURE)
const lumi_tasks_binding *const fixture_binding = &binding;
#endif

/* The host has no inherited s16. This explicit test seam is not linked into
 * the ARM fixture or the library; the ARM fixture executes the real shim. */
#if !defined(__arm__) && !defined(__thumb__)
void lumi_tasks_lighting_dispatch(void *context, uint32_t caller_s16);
void lumi_task_lighting(void *context)
{
    lumi_tasks_lighting_dispatch(context, expected_s16);
}
#endif

static void check_dispatch(void)
{
    lumi_tasks_binding bad = binding;
    unsigned int task;

    service.tick = 123;
    vm.image[0x1F54] = 0x21;
    vm.image[0x1F55] = 0x43;
    vm.image[0x1F56] = 0x65;
    vm.image[0x1F57] = 0x87;
    for (task = 0; task < LUMI_SCHED_BOOT_TASKS; ++task) {
        selected = task;
        assert(tasks[task].context == &binding);
        tasks[task].task(tasks[task].context);
        assert(calls == task + 1 && seen[task] == task);
    }
    assert(clock_state.ticks == 1 && consumer.frames == 1 && service.tick == 124);
    assert(consumer_env.tick == 0xDEADBEEFu && lighting_env.tick == 0xDEADBEEFu);
    assert(lighting_env.caller_s16 == 0xDEADBEEFu);
    /* A second call sees live scalar changes, not registration-time copies. */
    vm.scale_leds = 2;
    in.state71 = 5;
    in.saving = 1;
    in.mode = 3;
    buttons.down[0] = 91;
    usb.state = 7;
    in.usb_mode = 12;
    in.usb_cluster = 23;
    service.tick = 9999;
    selected = 4;
    assert(lumi_tasks_run(&binding, 4, expected_s16) == LUMI_KEYS_OK);
    assert(lumi_tasks_run(NULL, 4, 0) == LUMI_KEYS_INVALID);
    assert(lumi_tasks_run(&binding, 9, 0) == LUMI_KEYS_INVALID);
    bad.clock = NULL;
    assert(lumi_tasks_run(&bad, 0, 0) == LUMI_KEYS_INVALID);
    assert(lumi_tasks_run(&bad, 7, 0) == LUMI_KEYS_INVALID);
    bad = binding;
    bad.service = NULL;
    assert(lumi_tasks_run(&bad, 2, 0) == LUMI_KEYS_INVALID);
    assert(lumi_tasks_run(&bad, 4, 0) == LUMI_KEYS_INVALID);
    bad = binding;
    bad.vm = NULL;
    assert(lumi_tasks_run(&bad, 4, 0) == LUMI_KEYS_INVALID);
    assert(calls == 10);
    answer = LUMI_KEYS_NUMERIC;
    selected = 2;
    assert(lumi_tasks_run(&binding, 2, 0) == LUMI_KEYS_NUMERIC && consumer.frames == 2);
#if !defined(LUMI_TASKS_ARM_FIXTURE)
    if (setjmp(stopped) == 0) {
        lumi_task_keys((void *)&binding);
        assert(!"refusal returned to the scheduler");
    }
    assert(consumer.frames == 3 && calls == 12);
#endif
}

int main(void)
{
    check_dispatch();
#if !defined(LUMI_TASKS_ARM_FIXTURE)
    puts("lumi_tasks: nine scripted dispatches, live scalar views, prefix failure and terminal refusal pass");
#endif
    return 0;
}
