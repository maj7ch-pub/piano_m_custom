#include "lumi_sched.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static lumi_sched sched;
static unsigned int calls[64], call_count;
/* marks[i]: the tasks task i marks while it runs, as a SysTick during it would. */
static unsigned int marks[LUMI_SCHED_TASKS];

static void task(void *context)
{
    unsigned int index = (unsigned int)(uintptr_t)context, i;

    assert(call_count < 64);
    calls[call_count++] = index;
    for (i = 0; i < LUMI_SCHED_TASKS; ++i) {
        if (marks[index] & 1u << i) {
            sched.pending[i] = 1;
            sched.any = 1;
        }
    }
}

static void boot(void)
{
    unsigned int i;

    lumi_sched_init(&sched);
    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i)
        assert(lumi_sched_register(&sched, lumi_sched_boot_period[i], task, (void *)(uintptr_t)i) == i);
    sched.direct[0] = 1;
    call_count = 0;
    for (i = 0; i < LUMI_SCHED_TASKS; ++i)
        marks[i] = 0;
}

static void test_boot(void)
{
    static const uint32_t first[LUMI_SCHED_BOOT_TASKS] = {10, 10, 15, 12, 210, 40, 2010, 60, 510};
    unsigned int i;

    boot();
    assert(sched.count == LUMI_SCHED_BOOT_TASKS);
    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i) {
        assert(sched.countdown[i] == first[i]);
        assert(sched.period[i] == lumi_sched_boot_period[i]);
        assert(sched.pending[i] == 0);
        assert(sched.direct[i] == (i == 0));
    }
    assert(sched.task[9] == NULL && sched.countdown[9] == 0);
}

static void test_tick(void)
{
    unsigned int i;

    boot();
    for (i = 0; i < 9; ++i)
        lumi_sched_tick(&sched);
    assert(call_count == 0 && !sched.any && sched.tick == 9);
    lumi_sched_tick(&sched);
    /* Tasks 0 and 1 end their first period together: 0 runs, 1 is marked. */
    assert(call_count == 1 && calls[0] == 0);
    assert(sched.pending[1] == 1 && sched.any == 1 && sched.countdown[1] == 1);
    lumi_sched_tick(&sched);
    assert(call_count == 2 && calls[1] == 0);
    assert(sched.countdown[0] == 1 && sched.tick == 11);
}

static void test_run(void)
{
    boot();
    assert(lumi_sched_run(&sched) == 0);
    /* A mark without any is not run. */
    sched.pending[2] = 1;
    assert(lumi_sched_run(&sched) == 0 && call_count == 0 && sched.pending[2] == 1);
    sched.pending[5] = 1;
    sched.any = 1;
    assert(lumi_sched_run(&sched) == 1);
    assert(call_count == 2 && calls[0] == 2 && calls[1] == 5);
    assert(!sched.any && !sched.pending[2] && !sched.pending[5]);
}

static void test_marks_while_running(void)
{
    boot();
    marks[3] = 1u << 3 | 1u << 6 | 1u << 1;
    sched.pending[3] = 1;
    sched.any = 1;
    assert(lumi_sched_run(&sched) == 1);
    /* Its own mark is cleared after it returns, a later task runs in the same
     * pass, an earlier one waits for the next. */
    assert(call_count == 2 && calls[0] == 3 && calls[1] == 6);
    assert(sched.pending[3] == 0 && sched.pending[6] == 0 && sched.pending[1] == 1 && sched.any == 1);
    assert(lumi_sched_run(&sched) == 1);
    assert(call_count == 3 && calls[2] == 1 && !sched.any);
}

static void test_delay_and_wrap(void)
{
    lumi_sched_init(&sched);
    sched.delay = 2;
    sched.tick = 0xFFFFFFFFu;
    lumi_sched_tick(&sched);
    assert(sched.delay == 1 && sched.tick == 0);
    lumi_sched_tick(&sched);
    lumi_sched_tick(&sched);
    assert(sched.delay == 0 && sched.tick == 2);
    /* A countdown of 0 wraps instead of firing. */
    boot();
    sched.countdown[4] = 0;
    lumi_sched_tick(&sched);
    assert(sched.countdown[4] == 0xFFFFFFFFu && !sched.pending[4]);
}

int main(void)
{
    test_boot();
    test_tick();
    test_run();
    test_marks_while_running();
    test_delay_and_wrap();
    puts("lumi_sched: ok");
    return 0;
}
