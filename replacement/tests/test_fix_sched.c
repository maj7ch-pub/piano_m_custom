/* The scheduler's held fixes (docs/fixes/sched-1.md), built with the fixes on: T9 (a period
 * that ends in its task's run is run late), T10 (no wait with a task marked) and T27 (the ms
 * tick follows the periods that ended). Each has its faulty case and the case beside it that
 * stays as stock's.
 */
#include "lumi_boot.h"
#include "lumi_sched.h"
#include "lumi_service.h"

#include "../src/lumi_boot.c"
#include "../src/lumi_sched.c"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static lumi_sched sched;
static unsigned int runs[LUMI_SCHED_TASKS];
static unsigned int ticks_in_run[LUMI_SCHED_TASKS]; /* SysTick's ticks while the task runs */
static unsigned int run_limit[LUMI_SCHED_TASKS];    /* not 0: from this run on, none */
static const unsigned int ids[LUMI_SCHED_TASKS] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};

static void ticks(unsigned int n)
{
    while (n--)
        lumi_sched_tick(&sched);
}

static void task(void *context)
{
    unsigned int id = *(const unsigned int *)context;

    ++runs[id];
    if (run_limit[id] == 0 || runs[id] < run_limit[id])
        ticks(ticks_in_run[id]);
}

/* Tasks 0 to count - 1 with these periods, each at its period's start: stock's first period
 * (period / 2 + 10) is set aside. */
static void start(const uint32_t *period, unsigned int count)
{
    unsigned int i;

    lumi_sched_init(&sched);
    memset(runs, 0, sizeof runs);
    memset(ticks_in_run, 0, sizeof ticks_in_run);
    memset(run_limit, 0, sizeof run_limit);
    for (i = 0; i < count; ++i) {
        assert(lumi_sched_register(&sched, period[i], task, (void *)&ids[i]) == i);
        sched.countdown[i] = period[i];
    }
}

/* ---- T9 ---- */

static void test_t9_period_ends_in_the_run(void)
{
    static const uint32_t period[1] = {5};

    assert(LUMI_FIX_T9);
    start(period, 1);
    ticks(5);
    assert(sched.pending[0] == 1 && sched.any == 1);
    /* The run takes 7 ticks: the task's next period ends 5 ticks into it. Stock clears the
     * mark after the run and that period has no run. Fixed: the mark is set again. */
    ticks_in_run[0] = 7;
    assert(lumi_sched_run(&sched) == 1);
    assert(runs[0] == 1 && sched.pending[0] == 1 && sched.any == 1);
    /* It runs in the next pass: two periods, two runs. */
    ticks_in_run[0] = 0;
    assert(lumi_sched_run(&sched) == 1);
    assert(runs[0] == 2 && sched.pending[0] == 0 && sched.any == 0);
    assert(lumi_sched_run(&sched) == 0 && runs[0] == 2);
    /* Two periods end in one run: the mark holds one, as stock's holds one for a task that
     * waits. One late run, not two. */
    ticks(3);
    assert(sched.pending[0] == 1);
    ticks_in_run[0] = 11;
    assert(lumi_sched_run(&sched) == 1 && runs[0] == 3 && sched.pending[0] == 1);
    ticks_in_run[0] = 0;
    assert(lumi_sched_run(&sched) == 1 && runs[0] == 4 && sched.pending[0] == 0);
}

static void test_t9_period_ends_outside_the_run(void)
{
    static const uint32_t period[2] = {5, 5};
    unsigned int pass;

    assert(LUMI_FIX_T9);
    start(period, 2);
    /* Runs shorter than the period: one run a period, the mark clear after each pass, as
     * stock's. Task 1's period ends in task 0's run, before its own: that is its mark for
     * this pass, not a second one. */
    ticks(4);
    sched.countdown[1] = 3;
    ticks(1);
    for (pass = 0; pass < 6; ++pass) {
        ticks_in_run[0] = 2;
        ticks_in_run[1] = 1;
        assert(lumi_sched_run(&sched) == 1);
        assert(runs[0] == pass + 1 && runs[1] == pass + 1);
        assert(sched.pending[0] == 0 && sched.pending[1] == 0);
        ticks(2);
    }
    /* A task marked and waiting while two of its periods end has one run, as stock's. */
    start(period, 1);
    ticks(10);
    assert(lumi_sched_run(&sched) == 1 && runs[0] == 1 && sched.pending[0] == 0 && sched.any == 0);
}

/* ---- T10 ---- */

static unsigned int waits, waits_marked, wait_limit;
static unsigned int wait_ticks; /* ticks that pass in each wait */

static int wait_hook(void *context)
{
    (void)context;
    ++waits;
    waits_marked += sched.any;
    ticks(wait_ticks);
    return waits >= wait_limit;
}

static const lumi_boot_hooks loop_hooks = {.wait = wait_hook};
static const lumi_boot_env loop_env = {.hooks = &loop_hooks, .sched = &sched};

static void test_t10_marked_in_the_pass(void)
{
    static const uint32_t period[2] = {4, 4};

    assert(LUMI_FIX_T10);
    start(period, 2);
    ticks(4);
    /* Task 1's run takes 4 ticks: both tasks' next period ends in it, after task 0's turn
     * in this pass. Stock waits for an interrupt with task 0 marked (and loses task 1's
     * period, T9). Fixed: another pass at once, and the wait comes with no mark set. */
    ticks_in_run[1] = 4;
    run_limit[1] = 6;
    waits = waits_marked = 0;
    wait_limit = 1;
    wait_ticks = 0;
    assert(lumi_boot_main_loop(&loop_env) == LUMI_KEYS_OK);
    /* Each of task 1's first five runs marks both tasks again: six passes with no wait
     * between them, and every period that ended has had its run when the wait comes. */
    assert(waits == 1 && waits_marked == 0);
    assert(runs[0] == 6 && runs[1] == 6 && sched.pending[0] == 0 && sched.pending[1] == 0 && sched.any == 0);
}

static void test_t10_nothing_marked_in_the_pass(void)
{
    static const uint32_t period[2] = {4, 4};

    assert(LUMI_FIX_T10);
    start(period, 2);
    ticks(4);
    /* Runs that end before the next period: a pass, then the wait, as stock's; the tick
     * that marks the tasks comes in the wait. */
    waits = waits_marked = 0;
    wait_limit = 5;
    wait_ticks = 4;
    assert(lumi_boot_main_loop(&loop_env) == LUMI_KEYS_OK);
    assert(waits == 5 && waits_marked == 0 && runs[0] == 5 && runs[1] == 5);
    /* The wait's own ticks marked them for the pass the loop did not make. */
    assert(sched.any == 1 && sched.pending[0] == 1 && sched.pending[1] == 1);
}

/* ---- T27 ---- */

static lumi_service service;
static lumi_clock midi_clock;
static lumi_queue ring;
static uint8_t ring_buffer[64], enabled;
static uint32_t vm_tick, vm_calls, usb_calls;

static uint32_t bus_read(void *context, uint32_t address)
{
    (void)context;
    (void)address;
    return 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static void bus_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static int hook_usb(void *context)
{
    (void)context;
    ++usb_calls;
    return LUMI_KEYS_OK;
}

static int hook_nordic(void *context, uint32_t tick)
{
    (void)context;
    (void)tick;
    return LUMI_KEYS_OK;
}

static int hook_vm(void *context, uint32_t tick)
{
    (void)context;
    vm_tick = tick;
    ++vm_calls;
    return LUMI_KEYS_OK;
}

static void push(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)id;
    (void)a;
    (void)b;
    (void)c;
}

static const lumi_event_queue events = {NULL, push};
static const lumi_service_bus service_bus = {NULL, bus_read, bus_write, bus_write_byte};
static const lumi_service_hooks service_hooks = {NULL, hook_usb, hook_nordic, hook_vm};
static const lumi_service_env service_env = {&midi_clock, &events, &ring, &enabled, &service_bus,
                                             &service_hooks, &sched.lost[3]};

static void service_task(void *context)
{
    (void)context;
    assert(lumi_service_task(&service, &service_env) == LUMI_KEYS_OK);
}

static void idle(void *context)
{
    (void)context;
}

/* Task 3 with stock's period, 5 ticks, at its period's start; the pass after every tick. */
static void service_start(void)
{
    unsigned int i;

    lumi_sched_init(&sched);
    for (i = 0; i < 3; ++i)
        (void)lumi_sched_register(&sched, 100000, idle, NULL);
    assert(lumi_sched_register(&sched, lumi_sched_boot_period[3], service_task, NULL) == 3);
    sched.countdown[3] = lumi_sched_boot_period[3];
    lumi_service_init(&service);
    lumi_clock_init(&midi_clock);
    lumi_queue_init(&ring, ring_buffer, sizeof ring_buffer);
    vm_calls = usb_calls = 0;
}

static void run_to(uint32_t tick)
{
    while (sched.tick < tick) {
        ticks(1);
        (void)lumi_sched_run(&sched);
    }
}

static void test_t27_lost_calls(void)
{
    assert(LUMI_FIX_T27);
    service_start();
    run_to(200);
    assert(service.tick == 20 && vm_calls == 40 && sched.lost[3] == 0);
    /* The task waits marked for 12 ticks, as behind a long run of a task before it: two of
     * its periods end with the mark set and have no call. Stock's tick is a ms behind from
     * here on. Fixed: the two lost calls are counted as the ms they are. */
    ticks(5 + 12);
    assert(sched.lost[3] == 2);
    (void)lumi_sched_run(&sched);
    ticks(3);
    run_to(400);
    assert(vm_calls == 78 && usb_calls == 39);
    assert(service.tick == 40 && vm_tick == 40);
    /* One lost call is half a ms: it is counted with the next one. The phases have changed
     * slots meanwhile, as stock's: the calls still alternate. */
    ticks(5 + 6);
    assert(sched.lost[3] == 3);
    (void)lumi_sched_run(&sched);
    ticks(4);
    run_to(600);
    assert(vm_calls == 117 && usb_calls == 58);
    assert(service.tick == 60 && service.lost_half == 1);
    ticks(5 + 6);
    (void)lumi_sched_run(&sched);
    ticks(4);
    run_to(800);
    assert(sched.lost[3] == 4 && vm_calls == 156 && usb_calls == 78);
    assert(service.tick == 80 && service.lost_half == 0);
}

static void test_t27_no_lost_call(void)
{
    unsigned int ms;

    assert(LUMI_FIX_T27);
    service_start();
    /* Every period has its call: the tick is the calls' count, as stock's, one more at each
     * phase A, and the task's two phases alternate. */
    for (ms = 1; ms <= 50; ++ms) {
        run_to(10 * ms);
        assert(service.tick == ms && vm_tick == ms && vm_calls == 2 * ms && usb_calls == ms);
    }
    assert(sched.lost[3] == 0 && service.lost_seen == 0 && service.lost_half == 0);
    /* A call that is late within its period loses nothing. */
    ticks(5 + 4);
    (void)lumi_sched_run(&sched);
    run_to(600);
    assert(sched.lost[3] == 0 && service.tick == 60 && vm_calls == 120);
}

/* The count the tick is corrected by: a period that ends with the mark set. With T9 on a
 * period that ends in the task's run is not one of them. */
static void test_t27_lost_count(void)
{
    static const uint32_t period[2] = {5, 5};

    assert(LUMI_FIX_T27 && LUMI_FIX_T9);
    start(period, 2);
    ticks(5);
    ticks_in_run[1] = 5; /* in task 1's run: task 0 marked again and waiting, task 1 in its run */
    (void)lumi_sched_run(&sched);
    assert(sched.lost[0] == 0 && sched.lost[1] == 0 && sched.pending[0] == 1 && sched.pending[1] == 1);
    ticks(5); /* both wait marked */
    assert(sched.lost[0] == 1 && sched.lost[1] == 1);
    ticks_in_run[1] = 0;
    (void)lumi_sched_run(&sched);
    assert(sched.lost[0] == 1 && sched.lost[1] == 1 && runs[0] == 2 && runs[1] == 2);
}

int main(void)
{
    test_t9_period_ends_in_the_run();
    test_t9_period_ends_outside_the_run();
    test_t10_marked_in_the_pass();
    test_t10_nothing_marked_in_the_pass();
    test_t27_lost_calls();
    test_t27_no_lost_call();
    test_t27_lost_count();
    puts("test_fix_sched: ok");
    return 0;
}
