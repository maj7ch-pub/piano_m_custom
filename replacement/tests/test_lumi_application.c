/* Orchestration/dispatch boundary ONLY: module bodies are scripted here.
 * Their stock/native comparisons remain separate; this is not a boot MMIO,
 * exception-delivery, live-state-map or whole-application parity claim. */
#include "lumi_application.h"
#include "lumi_startup.h"

#include <stddef.h>

#if defined(LUMI_APPLICATION_ARM_FIXTURE)
volatile unsigned int fixture_assertions;
#define assert(condition) do { if (!(condition)) ++fixture_assertions; } while (0)
#else
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#endif

enum { ENTRY = 1, MEMORY, START, CLOCKS, CONSTRUCTORS, CONSTRUCT, BOARD, LEDS, NORDIC, USB,
       LATE, MAIN, TICK, ADC, SELECT, LED_IRQ, REARM, USB_IRQ };

volatile unsigned int fixture_log[100], fixture_count, fixture_failure;
static lumi_boot boot;
static lumi_sched sched;
#if defined(LUMI_APPLICATION_ARM_FIXTURE)
const uint32_t fixture_delay_offset = offsetof(lumi_sched, delay);
#endif
static lumi_scan scan;
static lumi_consumer consumer;
static lumi_midi_in in;
static lumi_leds leds;
static lumi_nordic nordic;
static lumi_usb usb;
static const lumi_boot_hooks boot_hooks = {0};
static const lumi_boot_task tasks[LUMI_SCHED_BOOT_TASKS] = {{0}};
static const lumi_leds_env leds_env = {0};
static const lumi_nordic_env nordic_env = {0};
static const lumi_usb_env usb_env = {0};
static unsigned int accesses;

static uint32_t read_word(void *context, uint32_t address)
{
    assert(context == &accesses);
    assert(address == LUMI_SCAN_ADC_DR);
    ++accesses;
    return 1234;
}

static void write_word(void *context, uint32_t address, uint32_t value)
{
    assert(context == &accesses);
    assert(address == LUMI_SCAN_ADC_CR2 && value == 42);
    ++accesses;
}

static const lumi_boot_bus bus = {&accesses, read_word, write_word, NULL};
static const lumi_boot_env boot_env = {
    .bus = &bus, .hooks = &boot_hooks, .sched = &sched, .midi_in = &in,
    .scan = &scan, .consumer = &consumer, .tasks = tasks
};

#if !defined(LUMI_APPLICATION_ARM_FIXTURE)
static jmp_buf refused;
#endif

static void on_refusal(int status)
{
    assert(status == LUMI_KEYS_UNSUPPORTED);
#if !defined(LUMI_APPLICATION_ARM_FIXTURE)
    longjmp(refused, 1);
#endif
}

static void start(void);
static int construct(void);

const lumi_application_binding lumi_application = {
    start, &boot, &boot_env, construct, &leds, &leds_env, &nordic, &nordic_env, &usb, &usb_env, on_refusal
};

static int record(unsigned int step)
{
    assert(fixture_count < 100);
    fixture_log[fixture_count++] = step;
    return fixture_failure == step ? LUMI_KEYS_UNSUPPORTED : LUMI_KEYS_OK;
}

/* The state's startup values: it cannot fail. */
static void start(void)
{
    (void)record(START);
}

int lumi_boot_entry(const lumi_boot_env *env)
{
    assert(env == &boot_env);
    return record(ENTRY);
}

int lumi_boot_memory(const lumi_boot_env *env)
{
    assert(env == &boot_env);
    return record(MEMORY);
}

int lumi_boot_clocks(lumi_boot *b, const lumi_boot_env *env)
{
    assert(b == &boot && env->bus == &bus && env->tasks == tasks);
    return record(CLOCKS);
}

int lumi_boot_constructors(const lumi_boot_env *env)
{
    int status = record(CONSTRUCTORS);

    assert(env->preinit_count == 0 && env->preinit == NULL && env->init_count == 1);
    if (status == LUMI_KEYS_OK)
        env->init[0].task(env->init[0].context);
    return status;
}

static int construct(void)
{
    return record(CONSTRUCT);
}

int lumi_boot_board(lumi_boot *b, const lumi_boot_env *env)
{
    assert(b == &boot && env->scan == &scan);
    return record(BOARD);
}

int lumi_leds_start(lumi_leds *s, const lumi_leds_env *env)
{
    assert(s == &leds && env == &leds_env);
    return record(LEDS);
}

int lumi_nordic_start(lumi_nordic *s, const lumi_nordic_env *env)
{
    assert(s == &nordic && env == &nordic_env);
    return record(NORDIC);
}

int lumi_usb_start(lumi_usb *s, const lumi_usb_env *env)
{
    assert(s == &usb && env == &usb_env);
    return record(USB);
}

int lumi_boot_late(const lumi_boot_env *env)
{
    assert(env->consumer == &consumer && env->sched == &sched);
    return record(LATE);
}

int lumi_boot_main_loop(const lumi_boot_env *env)
{
    assert(env->sched == &sched);
    return record(MAIN);
}

void lumi_sched_tick(lumi_sched *s)
{
    assert(s == &sched);
    (void)record(TICK);
    if (s->delay != 0)
        --s->delay;
}

void lumi_scan_eoc(lumi_scan *s, const lumi_scan_bus *b)
{
    assert(s == &scan && b->context == bus.context && b->read == bus.read && b->write == bus.write);
    assert(b->read(b->context, LUMI_SCAN_ADC_DR) == 1234);
    b->write(b->context, LUMI_SCAN_ADC_CR2, 42);
    (void)record(ADC);
}

int lumi_nordic_select(lumi_nordic *s, const lumi_nordic_env *env)
{
    assert(s == &nordic && env == &nordic_env);
    return record(SELECT);
}

int lumi_leds_irq(lumi_leds *s, const lumi_leds_env *env)
{
    assert(s == &leds && env == &leds_env);
    return record(LED_IRQ);
}

int lumi_nordic_dma(lumi_nordic *s, const lumi_nordic_env *env)
{
    assert(s == &nordic && env == &nordic_env);
    return record(REARM);
}

int lumi_usb_irq(lumi_usb *s, const lumi_usb_env *env)
{
    assert(s == &usb && env == &usb_env);
    return record(USB_IRQ);
}

#if !defined(LUMI_APPLICATION_ARM_FIXTURE)
int main(void)
{
    unsigned int step, i;
    const unsigned int expected[] = {START, CLOCKS, CONSTRUCTORS, CONSTRUCT, BOARD, LEDS, NORDIC, USB, LATE, MAIN};
    lumi_boot_env saved = boot_env;
    lumi_application_binding unmapped;

    assert(lumi_application_run(NULL) == LUMI_KEYS_INVALID && fixture_count == 0);
    unmapped = lumi_application;
    unmapped.construct = NULL;
    assert(lumi_application_run(&unmapped) == LUMI_KEYS_INVALID && fixture_count == 0);
    unmapped = lumi_application;
    unmapped.start = NULL;
    assert(lumi_application_run(&unmapped) == LUMI_KEYS_INVALID && fixture_count == 0);
    for (step = CLOCKS; step <= MAIN; ++step) {
        fixture_count = 0;
        fixture_failure = step;
        assert(lumi_application_run(&lumi_application) == LUMI_KEYS_UNSUPPORTED);
        assert(fixture_count == step - START + 1);
        for (i = 0; i < fixture_count; ++i)
            assert(fixture_log[i] == expected[i]);
    }
    fixture_count = fixture_failure = 0;
    assert(lumi_application_run(&lumi_application) == LUMI_KEYS_OK);
    assert(fixture_count == sizeof(expected) / sizeof(expected[0]));
    assert(memcmp(&boot_env, &saved, sizeof(saved)) == 0);
    fixture_count = 0;
    lumi_systick_interrupt();
    lumi_adc_interrupt();
    lumi_link_select_interrupt();
    lumi_led_dma_interrupt();
    lumi_nordic_rearm_interrupt();
    lumi_usb_interrupt();
    assert(fixture_count == 6 && accesses == 2);
    for (i = 0; i < 6; ++i)
        assert(fixture_log[i] == TICK + i);
    lumi_application_usb_wait(&sched, 0);
    fixture_failure = USB_IRQ;
    if (setjmp(refused) == 0) {
        lumi_usb_interrupt();
        assert(!"refused IRQ returned");
    }
    puts("lumi_application: scripted startup order, stop prefixes and six IRQ dispatches pass");
    return 0;
}
#endif
