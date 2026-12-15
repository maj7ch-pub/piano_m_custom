#include "lumi_service.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* The bus log: kind 'r', 'w' or 'b', address, written value. */
typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access log_[16];
static unsigned int log_count;
static uint32_t cr1 = 0x10, dier = 0x40;
/* The hooks' calls in order ('u' usb, 'n' nordic, 'v' vm), their ticks, and
 * the status each returns. */
static char calls[8];
static uint32_t ticks[8];
static unsigned int call_count;
static int usb_status, nordic_status, vm_status;
static unsigned int events;

static void note(char kind, uint32_t address, uint32_t value)
{
    assert(log_count < 16);
    log_[log_count].kind = kind;
    log_[log_count].address = address;
    log_[log_count].value = value;
    ++log_count;
}

static uint32_t bus_read(void *context, uint32_t address)
{
    (void)context;
    note('r', address, 0);
    return address == LUMI_SERVICE_TIM4_CR1 ? cr1 : address == LUMI_SERVICE_TIM4_DIER ? dier : 0xDEAD;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    note('w', address, value);
}

static void bus_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    note('b', address, value);
}

static int call(char kind, uint32_t tick, int status)
{
    assert(call_count < 8);
    calls[call_count] = kind;
    ticks[call_count] = tick;
    ++call_count;
    return status;
}

static int usb(void *context)
{
    (void)context;
    return call('u', 0, usb_status);
}

static int nordic(void *context, uint32_t tick)
{
    (void)context;
    return call('n', tick, nordic_status);
}

static int vm(void *context, uint32_t tick)
{
    (void)context;
    return call('v', tick, vm_status);
}

static void push(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)id;
    (void)a;
    (void)b;
    (void)c;
    ++events;
}

static lumi_service service;
static lumi_clock clock_;
static lumi_queue ring;
static uint8_t ring_buffer[64];
static uint8_t enabled;
static const lumi_event_queue queue = {NULL, push};
static const lumi_service_bus bus = {NULL, bus_read, bus_write, bus_write_byte};
static const lumi_service_hooks hooks = {NULL, usb, nordic, vm};
static const lumi_service_env env = {&clock_, &queue, &ring, &enabled, &bus, &hooks};

static void boot(void)
{
    lumi_service_init(&service);
    lumi_clock_init(&clock_);
    lumi_queue_init(&ring, ring_buffer, sizeof ring_buffer);
    enabled = 0;
    usb_status = nordic_status = vm_status = LUMI_KEYS_OK;
}

static void step(void)
{
    log_count = call_count = 0;
}

static void test_first_calls(void)
{
    boot();
    assert(service.tick == 0 && service.phase == 0 && service.timer_set == 0);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    /* Phase A: the tick, then TIM4's count and its set-up, the VM part. */
    assert(service.tick == 1 && service.phase == 1 && service.timer_set == 1);
    assert(call_count == 1 && calls[0] == 'v' && ticks[0] == 1);
    assert(log_count == 8);
    assert(log_[0].kind == 'w' && log_[0].address == LUMI_SERVICE_TIM4_CNT && log_[0].value == 0);
    assert(log_[1].kind == 'w' && log_[1].address == LUMI_SERVICE_TIM4_PSC && log_[1].value == 0x1C2);
    assert(log_[2].kind == 'r' && log_[2].address == LUMI_SERVICE_TIM4_CR1);
    assert(log_[3].kind == 'w' && log_[3].address == LUMI_SERVICE_TIM4_CR1 && log_[3].value == 0x91);
    assert(log_[4].kind == 'r' && log_[4].address == LUMI_SERVICE_TIM4_DIER);
    assert(log_[5].kind == 'w' && log_[5].address == LUMI_SERVICE_TIM4_DIER && log_[5].value == 0x41);
    assert(log_[6].kind == 'w' && log_[6].address == LUMI_SERVICE_NVIC_ICPR0 && log_[6].value == 0x40000000u);
    assert(log_[7].kind == 'b' && log_[7].address == LUMI_SERVICE_NVIC_IPR30 && log_[7].value == 0x50);
    /* Phase B: the USB, no tick; only the count reset. */
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(service.tick == 1 && service.phase == 0);
    assert(call_count == 2 && calls[0] == 'u' && calls[1] == 'v' && ticks[1] == 1);
    assert(log_count == 1 && log_[0].address == LUMI_SERVICE_TIM4_CNT);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(service.tick == 2 && service.phase == 1 && call_count == 1 && ticks[0] == 2 && log_count == 1);
}

static void test_clock(void)
{
    boot();
    /* Due in phase B: not checked. */
    service.phase = 1;
    clock_.ticks = 208;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(clock_.ticks == 208 && clock_.pulse == 0);
    /* Phase A: one below the period, no pulse; at it, the pulse. */
    clock_.ticks = 207;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(clock_.ticks == 207 && clock_.pulse == 0);
    clock_.ticks = 208;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(clock_.ticks == 208 && clock_.pulse == 0);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(clock_.ticks == 0 && clock_.sum == 208 && clock_.pulse == 1);
    /* Following an external clock: no internal pulse. */
    clock_.external = 1;
    clock_.ticks = 5000;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(clock_.ticks == 5000 && clock_.pulse == 1);
    /* The sixth pulse queues the 16th. */
    clock_.external = 0;
    clock_.pulse = 5;
    events = 0;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(events == 1 && clock_.pulse == 0 && clock_.sixteenth == 1);
}

static void test_nordic(void)
{
    static const uint8_t bytes[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t taken[5];

    boot();
    lumi_queue_append(&ring, bytes, 8);
    /* Not enabled: not called, whatever waits. */
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(call_count == 1 && calls[0] == 'v');
    enabled = 1;
    lumi_queue_read(&ring, taken, 5);
    assert(lumi_queue_used(&ring) == 3);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(call_count == 2 && calls[0] == 'u' && calls[1] == 'v');
    /* More than 3: called with the tick, after phase A's count. */
    lumi_queue_append(&ring, bytes, 1);
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(call_count == 2 && calls[0] == 'n' && ticks[0] == 2 && calls[1] == 'v');
    /* The hook reads nothing here, so it runs again. */
    enabled = 0x80;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(call_count == 3 && calls[0] == 'u' && calls[1] == 'n' && calls[2] == 'v');
}

static void test_failures(void)
{
    static const uint8_t bytes[4] = {0};

    boot();
    enabled = 1;
    lumi_queue_append(&ring, bytes, 4);
    service.phase = 1;
    usb_status = LUMI_KEYS_UNSUPPORTED;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_UNSUPPORTED);
    assert(call_count == 1 && log_count == 0 && service.phase == 1 && service.timer_set == 0);
    usb_status = LUMI_KEYS_OK;
    nordic_status = LUMI_KEYS_INVALID;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_INVALID);
    assert(call_count == 2 && log_count == 0 && service.phase == 1);
    /* The VM part's failure: TIM4 set up, the phase kept. */
    nordic_status = LUMI_KEYS_OK;
    vm_status = LUMI_KEYS_UNSUPPORTED;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_UNSUPPORTED);
    assert(call_count == 3 && log_count == 8 && service.phase == 1 && service.timer_set == 1);
}

static void test_phase_and_wrap(void)
{
    lumi_service_env broken = env;

    boot();
    /* Any nonzero phase is B; the toggle flips bit 0 only. */
    service.phase = 2;
    service.tick = 0xFFFFFFFFu;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(service.phase == 3 && service.tick == 0xFFFFFFFFu && calls[0] == 'u');
    service.phase = 0;
    step();
    assert(lumi_service_task(&service, &env) == LUMI_KEYS_OK);
    assert(service.tick == 0 && ticks[0] == 0);
    /* NULLs: nothing done. */
    step();
    assert(lumi_service_task(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_service_task(&service, NULL) == LUMI_KEYS_INVALID);
    broken.nordic_enabled = NULL;
    assert(lumi_service_task(&service, &broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.hooks = NULL;
    assert(lumi_service_task(&service, &broken) == LUMI_KEYS_INVALID);
    assert(call_count == 0 && log_count == 0 && service.phase == 1 && service.tick == 0);
}

int main(void)
{
    test_first_calls();
    test_clock();
    test_nordic();
    test_failures();
    test_phase_and_wrap();
    puts("lumi_service: ok");
    return 0;
}
