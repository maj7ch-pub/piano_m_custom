/* The last resort (docs/fixes/r1.md), built with the fixes on: for each task that may skip a
 * run, the failing status put in, the run skipped and counted, what the run left behind, and
 * the next run as if nothing had happened; then the limit, after which a task stops as
 * stock's does, and the three tasks that stop at once.
 */
#include "lumi_tasks.h"

#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#define BASE LUMI_LEDS_ADDRESS
#define SR1 0x40005414u

void lumi_tasks_lighting_dispatch(void *context, uint32_t caller_s16);

static jmp_buf stopped;
static int stop_status;

static void stop(int status)
{
    stop_status = status;
    longjmp(stopped, 1);
}

/* One run of a task as the scheduler makes it: 0 when it came back, 1 when it stopped. */
static int run(void (*task)(void *), const lumi_tasks_binding *b)
{
    if (setjmp(stopped) != 0)
        return 1;
    task((void *)(uintptr_t)b);
    return 0;
}

static void lighting_task(void *context)
{
    lumi_tasks_lighting_dispatch(context, 0);
}

static int skipped_are(unsigned int task, unsigned int count)
{
    unsigned int i;

    for (i = 0; i < LUMI_SCHED_BOOT_TASKS; ++i)
        if (lumi_tasks_skipped[i] != (i == task ? count : 0))
            return 0;
    return 1;
}

static void clear(void)
{
    memset(lumi_tasks_skipped, 0, sizeof lumi_tasks_skipped);
    stop_status = LUMI_KEYS_OK;
}

/* ---- tasks 5, 6 and 8: the sides, the poll, the heartbeat ---- */

static int send_answer, active_answer;
static unsigned int sends;

static int send(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    assert(message[0] == 0xF0 && message[length - 1] == 0xF7);
    if (send_answer == LUMI_KEYS_OK)
        ++sends;
    return send_answer;
}

static int usb_active(void *context, uint8_t *value)
{
    (void)context;
    if (active_answer == LUMI_KEYS_OK)
        *value = 1;
    return active_answer;
}

static const lumi_periodic_hooks hooks = {NULL, send, usb_active};
static lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];
static uint8_t state71, bytes[256], reference_bytes[256];
static lumi_queue nordic, reference;

static void test_sides_skipped(void)
{
    const lumi_periodic_env env = {&state71, pairs, &nordic, &hooks};
    const lumi_tasks_binding b = {.periodic_env = &env, .stop = stop};

    clear();
    state71 = 1;
    sends = 0;
    send_answer = LUMI_KEYS_UNSUPPORTED;
    assert(run(lumi_task_sides, &b) == 0 && skipped_are(5, 1) && sends == 0);
    send_answer = LUMI_KEYS_OK;
    assert(run(lumi_task_sides, &b) == 0 && skipped_are(5, 1) && sends == 1);
}

static int same_queue(void)
{
    return nordic.read == reference.read && nordic.write == reference.write &&
           memcmp(bytes, reference_bytes, sizeof bytes) == 0;
}

static void test_poll_skipped(void)
{
    static const uint8_t poll[8] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3C, 0x2D, 0xF7};
    static const uint8_t state[7] = {0xF0, 0x00, 0x21, 0x10, 0x51, 0x01, 0xF7};
    const lumi_periodic_env env = {&state71, pairs, &nordic, &hooks};
    const lumi_tasks_binding b = {.periodic_env = &env, .stop = stop};

    clear();
    memset(bytes, 0, sizeof bytes);
    memset(reference_bytes, 0, sizeof reference_bytes);
    lumi_queue_init(&nordic, bytes, sizeof bytes);
    lumi_queue_init(&reference, reference_bytes, sizeof reference_bytes);
    /* The run that fails has queued the poll, whole, and nothing of the state message. */
    active_answer = LUMI_KEYS_INVALID;
    assert(run(lumi_task_poll, &b) == 0 && skipped_are(6, 1));
    lumi_queue_push_sysex(&reference, poll, sizeof poll);
    assert(same_queue() && lumi_queue_used(&nordic) % 4 == 0);
    /* The next run queues both, as after a run that never failed. */
    active_answer = LUMI_KEYS_OK;
    assert(run(lumi_task_poll, &b) == 0 && skipped_are(6, 1));
    lumi_queue_push_sysex(&reference, poll, sizeof poll);
    lumi_queue_push_sysex(&reference, state, sizeof state);
    assert(same_queue());
}

/* The heartbeat: three runs skipped, the count kept at the limit, the fourth stops as
 * stock's first does. Nothing was queued by any of them. */
static void test_heartbeat_limit(void)
{
    static const uint8_t heartbeat[6] = {0xF0, 0x00, 0x21, 0x10, 0x50, 0xF7};
    const lumi_periodic_env none = {&state71, pairs, NULL, &hooks}, env = {&state71, pairs, &nordic, &hooks};
    const lumi_tasks_binding bad = {.periodic_env = &none, .stop = stop}, b = {.periodic_env = &env, .stop = stop};
    unsigned int i;

    clear();
    memset(bytes, 0, sizeof bytes);
    memset(reference_bytes, 0, sizeof reference_bytes);
    lumi_queue_init(&nordic, bytes, sizeof bytes);
    lumi_queue_init(&reference, reference_bytes, sizeof reference_bytes);
    for (i = 1; i <= LUMI_TASKS_SKIPS; ++i)
        assert(run(lumi_task_heartbeat, &bad) == 0 && skipped_are(8, i));
    /* A good run between them does not give the count back. */
    assert(run(lumi_task_heartbeat, &b) == 0 && skipped_are(8, LUMI_TASKS_SKIPS));
    lumi_queue_push_sysex(&reference, heartbeat, sizeof heartbeat);
    assert(same_queue());
    assert(run(lumi_task_heartbeat, &bad) == 1 && stop_status == LUMI_KEYS_INVALID);
    assert(skipped_are(8, LUMI_TASKS_SKIPS) && same_queue());
    stop_status = LUMI_KEYS_OK;
    assert(run(lumi_task_heartbeat, &bad) == 1 && stop_status == LUMI_KEYS_INVALID);
}

/* ---- tasks 0 and 7: the clock's tick and the tempo ---- */

static void test_clock_tempo_skipped(void)
{
    static lumi_clock clock_state, before;
    static lumi_config config;
    const lumi_tasks_binding b = {.clock = &clock_state, .config = &config.table, .stop = stop};
    lumi_tasks_binding bad = b;

    clear();
    lumi_config_init(&config);
    memset(&clock_state, 0, sizeof clock_state);
    before = clock_state;
    bad.clock = NULL;
    assert(run(lumi_task_clock, &bad) == 0 && skipped_are(0, 1));
    assert(memcmp(&clock_state, &before, sizeof before) == 0);
    assert(run(lumi_task_clock, &b) == 0 && clock_state.ticks == 1 && skipped_are(0, 1));
    clear();
    before = clock_state;
    bad = b;
    bad.config = NULL;
    assert(run(lumi_task_tempo, &bad) == 0 && skipped_are(7, 1));
    assert(memcmp(&clock_state, &before, sizeof before) == 0);
    assert(run(lumi_task_tempo, &b) == 0 && skipped_are(7, 1));
}

/* ---- task 4: the lighting ---- */

static unsigned int bus_writes;

/* A bus whose I2C always answers at once: SR1 shows SB, ADDR and TxE. */
static uint32_t bus_read(void *context, uint32_t address)
{
    (void)context;
    return address == SR1 ? 0x83u : 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
    ++bus_writes;
}

static void bus_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
    ++bus_writes;
}

static const lumi_leds_bus bus = {NULL, bus_read, bus_write, bus_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env leds_env = {BASE, frame, &bus};
static lumi_leds leds, leds_reference;
static lumi_config lighting_config;
static lumi_keys keys;
static uint8_t key_note[LUMI_LIGHTING_KEYS], repaint;
static uint32_t notes[4], activity;
static float brightness;
static lumi_lighting lighting, lighting_reference;
static lumi_lighting_env lighting_env;
static lumi_service service;
static lumi_vm vm;
static lumi_midi_in in;
static lumi_usb usb;
static lumi_buttons buttons;

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

/* Configuration 0's three drivers, a colour on every key, nothing sounding, tick 5000. */
static void lighting_setup(void)
{
    unsigned int k;

    lumi_leds_init(&leds);
    leds.block[LUMI_LEDS_CONFIGURATION] = 0;
    store32(leds.block + LUMI_LEDS_DRIVERS, BASE + 0x004);
    store32(leds.block + LUMI_LEDS_DRIVERS + 4, BASE + 0x02C);
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, BASE + 0x054);
    for (k = 0; k < LUMI_LEDS_FRAME; ++k)
        frame[k] = 0xFF102030u + k;
    lumi_config_init(&lighting_config);
    memset(&keys, 0, sizeof keys);
    memset(bytes, 0, sizeof bytes);
    lumi_queue_init(&nordic, bytes, sizeof bytes);
    memset(key_note, 0xFF, sizeof key_note);
    memset(notes, 0, sizeof notes);
    repaint = 1;
    activity = 0;
    brightness = 1.0f;
    lumi_lighting_init(&lighting);
    memset(&lighting_env, 0, sizeof lighting_env);
    lighting_env.leds = &leds;
    lighting_env.leds_env = &leds_env;
    lighting_env.config = &lighting_config.table;
    lighting_env.keys = &keys;
    lighting_env.nordic = &nordic;
    lighting_env.key_note = key_note;
    lighting_env.notes = notes;
    lighting_env.repaint = &repaint;
    lighting_env.brightness = &brightness;
    lighting_env.activity = &activity;
    memset(&vm, 0, sizeof vm);
    vm.scale_leds = 1;
    vm.image[0x1F54] = 1;
    memset(&in, 0, sizeof in);
    memset(&usb, 0, sizeof usb);
    memset(&buttons, 0, sizeof buttons);
    service.tick = 5000;
    bus_writes = 0;
}

/* The third driver's pointer is no driver's: the refresh sets sixteen keys and fails at the
 * seventeenth. The run is skipped with no transfer begun and the repaint still asked for;
 * with the pointer back, the next run leaves the LED block and the lighting's state as one
 * run does that never failed. */
static void test_lighting_skipped(void)
{
    const lumi_tasks_binding b = {.lighting = &lighting, .lighting_env = &lighting_env, .service = &service,
                                  .vm = &vm, .in = &in, .usb = &usb, .buttons = &buttons, .stop = stop};
    lumi_tasks_binding bad = b;
    unsigned int reference_writes;

    clear();
    lighting_setup();
    assert(run(lighting_task, &b) == 0 && skipped_are(4, 0) && repaint == 0 && bus_writes != 0);
    leds_reference = leds;
    lighting_reference = lighting;
    reference_writes = bus_writes;

    lighting_setup();
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, BASE + 0x055);
    assert(run(lighting_task, &b) == 0 && skipped_are(4, 1));
    assert(repaint == 1 && bus_writes == 0 && leds.done == leds_reference.done);
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, BASE + 0x054);
    assert(run(lighting_task, &b) == 0 && skipped_are(4, 1) && repaint == 0);
    assert(bus_writes == reference_writes);
    assert(memcmp(&leds, &leds_reference, sizeof leds) == 0);
    assert(memcmp(&lighting, &lighting_reference, sizeof lighting) == 0);

    /* A binding without its lighting: skipped before anything is read. */
    clear();
    bad.lighting_env = NULL;
    assert(run(lighting_task, &bad) == 0 && skipped_are(4, 1));
}

/* ---- the limit for each task that skips, and the three that never do ---- */

static void test_stops(void)
{
    static void (*const skipping[])(void *) = {lumi_task_clock, lighting_task, lumi_task_sides, lumi_task_poll,
                                               lumi_task_tempo, lumi_task_heartbeat};
    static const uint8_t number[] = {0, 4, 5, 6, 7, 8};
    static void (*const stopping[])(void *) = {lumi_task_leds, lumi_task_keys, lumi_task_service};
    /* Every pointer NULL: each task's own check refuses it. */
    const lumi_tasks_binding bad = {.stop = stop};
    unsigned int i, n;

    for (i = 0; i < sizeof skipping / sizeof skipping[0]; ++i) {
        clear();
        for (n = 1; n <= LUMI_TASKS_SKIPS; ++n)
            assert(run(skipping[i], &bad) == 0 && skipped_are(number[i], n));
        assert(run(skipping[i], &bad) == 1 && stop_status == LUMI_KEYS_INVALID);
        assert(skipped_are(number[i], LUMI_TASKS_SKIPS));
    }
    clear();
    for (i = 0; i < sizeof stopping / sizeof stopping[0]; ++i) {
        stop_status = LUMI_KEYS_OK;
        assert(run(stopping[i], &bad) == 1 && stop_status == LUMI_KEYS_INVALID && skipped_are(0, 0));
    }
}

int main(void)
{
    test_sides_skipped();
    test_poll_skipped();
    test_heartbeat_limit();
    test_clock_tempo_skipped();
    test_lighting_skipped();
    test_stops();
    puts("fix r1: sides, poll, heartbeat, clock, tempo and lighting skip a failed run and count it, "
         "stop after three; LEDs, keys and service stop at once");
    return 0;
}
