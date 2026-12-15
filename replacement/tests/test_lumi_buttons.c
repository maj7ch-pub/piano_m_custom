#include "lumi_buttons.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { EVENT = 1, RESET, OVERLAY };

/* The hooks' calls in order: kind, then the event's id and arguments. */
static uint32_t calls[16][5];
static unsigned int ncalls;
static int event_status[2], reset_status, overlay_status;
static unsigned int events;

static void record(uint32_t kind, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    assert(ncalls < sizeof calls / sizeof calls[0]);
    calls[ncalls][0] = kind;
    calls[ncalls][1] = id;
    calls[ncalls][2] = a;
    calls[ncalls][3] = b;
    calls[ncalls][4] = c;
    ++ncalls;
}

static int event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    record(EVENT, id, a, b, c);
    return event_status[events++ % 2];
}

static int factory_reset(void *context)
{
    (void)context;
    record(RESET, 0, 0, 0, 0);
    return reset_status;
}

static int overlay(void *context)
{
    (void)context;
    record(OVERLAY, 0, 0, 0, 0);
    return overlay_status;
}

static lumi_buttons buttons;
static uint8_t down_bytes[LUMI_BUTTONS + 1], changed[LUMI_BUTTONS + 1];
static uint32_t activity;
static const lumi_buttons_hooks hooks = {NULL, event, factory_reset, overlay};
static lumi_buttons_env env = {down_bytes, changed, &activity, 0, &hooks};

static void boot(uint32_t tick)
{
    memset(&buttons, 0x5A, sizeof buttons);
    lumi_buttons_init(&buttons);
    memset(down_bytes, 0, sizeof down_bytes);
    memset(changed, 0, sizeof changed);
    activity = 0;
    env.tick = tick;
    ncalls = events = 0;
    event_status[0] = event_status[1] = reset_status = overlay_status = LUMI_KEYS_OK;
}

static void expect(unsigned int i, uint32_t kind, uint32_t a, uint32_t b)
{
    assert(i < ncalls && calls[i][0] == kind);
    if (kind == EVENT)
        assert(calls[i][1] == LUMI_BUTTONS_EVENT && calls[i][2] == a && calls[i][3] == b && calls[i][4] == 0);
}

/* An edge's bytes for the key task and the activity time, then n calls. */
static void expect_edge(uint32_t button, uint8_t down, unsigned int n)
{
    assert(down_bytes[button] == down && changed[button] == 1 && activity == env.tick && ncalls == n);
    changed[button] = 0;
    activity = 0;
    ncalls = 0;
}

static void test_init(void)
{
    boot(0);
    assert(buttons.down[0] == 0 && buttons.down[1] == 0 && buttons.down[2] == 0 && buttons.reset_held == 0);
    lumi_buttons_init(NULL);
}

static void test_guard(void)
{
    uint32_t button;

    /* At most 199 ms: nothing, any button. */
    for (button = 0; button < 300; button += 7) {
        boot(199);
        assert(lumi_buttons_edge(&buttons, &env, button, 1) == LUMI_KEYS_OK);
        assert(ncalls == 0 && activity == 0 && buttons.down[0] == 0 && buttons.down[1] == 0 &&
               buttons.down[2] == 0);
        assert(down_bytes[0] == 0 && changed[0] == 0 && down_bytes[3] == 0 && changed[3] == 0);
    }
    boot(0);
    assert(lumi_buttons_edge(&buttons, &env, 1, 1) == LUMI_KEYS_OK && ncalls == 0 && changed[1] == 0);
    /* From 200 on, and past 2^31 (unsigned). */
    boot(200);
    assert(lumi_buttons_edge(&buttons, &env, 1, 1) == LUMI_KEYS_OK);
    expect_edge(1, 1, 2);
    boot(0x80000000u);
    assert(lumi_buttons_edge(&buttons, &env, 2, 1) == LUMI_KEYS_OK);
    expect_edge(2, 1, 2);
}

static void test_buttons_1_2(void)
{
    uint32_t button;

    for (button = 1; button <= 2; ++button) {
        boot(1000);
        /* Press: the overlay object first, then the event. */
        assert(lumi_buttons_edge(&buttons, &env, button, 1) == LUMI_KEYS_OK);
        expect(0, OVERLAY, 0, 0);
        expect(1, EVENT, button, 1);
        assert(buttons.down[button] == 1 && buttons.down[3 - button] == 0 && buttons.down[0] == 0);
        expect_edge(button, 1, 2);
        /* Release: the event only. */
        env.tick = 1001;
        assert(lumi_buttons_edge(&buttons, &env, button, 0) == LUMI_KEYS_OK);
        expect(0, EVENT, button, 0);
        assert(buttons.down[button] == 0);
        expect_edge(button, 0, 1);
        /* The byte takes the low byte, the word all of it. */
        assert(lumi_buttons_edge(&buttons, &env, button, 0x102) == LUMI_KEYS_OK);
        expect(0, OVERLAY, 0, 0);
        expect(1, EVENT, button, 0x102);
        assert(buttons.down[button] == 0x102);
        expect_edge(button, 2, 2);
        assert(buttons.reset_held == 0 && down_bytes[0] == 0 && changed[0] == 0);
    }
}

static void test_button_0(void)
{
    boot(500);
    /* Two events: the power button's, then its own; no overlay. */
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect(0, EVENT, 0xFFFFFFFFu, 1);
    expect(1, EVENT, 0, 1);
    assert(buttons.down[0] == 1);
    expect_edge(0, 1, 2);
    assert(lumi_buttons_edge(&buttons, &env, 0, 0) == LUMI_KEYS_OK);
    expect(0, EVENT, 0xFFFFFFFFu, 0);
    expect(1, EVENT, 0, 0);
    assert(buttons.down[0] == 0);
    expect_edge(0, 0, 2);
    /* Only one of buttons 1 and 2 held: an ordinary press. */
    down_bytes[1] = 1;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect(0, EVENT, 0xFFFFFFFFu, 1);
    expect_edge(0, 1, 2);
    down_bytes[1] = 0;
    down_bytes[2] = 1;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect_edge(0, 1, 2);
    assert(buttons.reset_held == 0);
}

static void test_factory_reset(void)
{
    boot(500);
    buttons.down[0] = 7;
    down_bytes[1] = down_bytes[2] = 1;
    /* Buttons 1 and 2 held, button 0 down: the reset, no event, no word. */
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect(0, RESET, 0, 0);
    assert(buttons.reset_held == 1 && buttons.down[0] == 7);
    expect_edge(0, 1, 1);
    /* Again while held: another reset. */
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect(0, RESET, 0, 0);
    expect_edge(0, 1, 1);
    /* A press with button 2 let go queues as usual and keeps the flag. */
    down_bytes[2] = 0;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_OK);
    expect(0, EVENT, 0xFFFFFFFFu, 1);
    expect(1, EVENT, 0, 1);
    assert(buttons.reset_held == 1 && buttons.down[0] == 1);
    expect_edge(0, 1, 2);
    /* The next release is swallowed: no event, no word; the bytes still. */
    assert(lumi_buttons_edge(&buttons, &env, 0, 0) == LUMI_KEYS_OK);
    assert(buttons.reset_held == 0 && buttons.down[0] == 1);
    expect_edge(0, 0, 0);
    /* The one after queues. */
    assert(lumi_buttons_edge(&buttons, &env, 0, 0) == LUMI_KEYS_OK);
    expect(0, EVENT, 0xFFFFFFFFu, 0);
    expect(1, EVENT, 0, 0);
    assert(buttons.down[0] == 0);
    expect_edge(0, 0, 2);
    /* A release with the flag clear and buttons 1 and 2 held: queued. */
    down_bytes[2] = 1;
    assert(lumi_buttons_edge(&buttons, &env, 0, 0) == LUMI_KEYS_OK);
    expect_edge(0, 0, 2);
    /* Edges of buttons 1 and 2 leave the flag alone. */
    buttons.reset_held = 1;
    assert(lumi_buttons_edge(&buttons, &env, 1, 0) == LUMI_KEYS_OK);
    assert(lumi_buttons_edge(&buttons, &env, 2, 1) == LUMI_KEYS_OK);
    assert(buttons.reset_held == 1);
}

static void test_unsupported(void)
{
    uint32_t button;

    for (button = 3; button < 0x100; button += 0x1F) {
        boot(200);
        assert(lumi_buttons_edge(&buttons, &env, button, 1) == LUMI_KEYS_UNSUPPORTED);
        assert(ncalls == 0 && activity == 0 && down_bytes[3] == 0 && changed[3] == 0);
    }
    assert(lumi_buttons_edge(&buttons, &env, 0xFFFFFFFFu, 0) == LUMI_KEYS_UNSUPPORTED);
}

static void test_failures(void)
{
    /* The reset's failure: the flag stays clear. */
    boot(500);
    down_bytes[1] = down_bytes[2] = 1;
    reset_status = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_UNSUPPORTED);
    assert(buttons.reset_held == 0);
    expect_edge(0, 1, 1);
    /* The first event's: no second event, no word. */
    boot(500);
    event_status[0] = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_UNSUPPORTED);
    assert(buttons.down[0] == 0);
    expect_edge(0, 1, 1);
    /* The second's: no word. */
    boot(500);
    event_status[1] = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_buttons_edge(&buttons, &env, 0, 1) == LUMI_KEYS_UNSUPPORTED);
    assert(buttons.down[0] == 0);
    expect_edge(0, 1, 2);
    /* Button 1's event: no word. */
    boot(500);
    event_status[0] = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_buttons_edge(&buttons, &env, 1, 1) == LUMI_KEYS_UNSUPPORTED);
    assert(buttons.down[1] == 0);
    expect_edge(1, 1, 2);
    /* The overlay's: no event, no word. */
    boot(500);
    overlay_status = LUMI_KEYS_UNSUPPORTED;
    assert(lumi_buttons_edge(&buttons, &env, 2, 1) == LUMI_KEYS_UNSUPPORTED);
    expect(0, OVERLAY, 0, 0);
    assert(buttons.down[2] == 0);
    expect_edge(2, 1, 1);
}

static void test_null(void)
{
    lumi_buttons_hooks broken_hooks = hooks;
    lumi_buttons_env broken = env;

    boot(500);
    assert(lumi_buttons_edge(NULL, &env, 0, 1) == LUMI_KEYS_INVALID);
    assert(lumi_buttons_edge(&buttons, NULL, 0, 1) == LUMI_KEYS_INVALID);
    broken.button_down = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken = env;
    broken.button_changed = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken = env;
    broken.activity = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken = env;
    broken.hooks = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken.hooks = &broken_hooks;
    broken_hooks.event = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken_hooks = hooks;
    broken_hooks.factory_reset = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    broken_hooks = hooks;
    broken_hooks.overlay = NULL;
    assert(lumi_buttons_edge(&buttons, &broken, 0, 1) == LUMI_KEYS_INVALID);
    assert(ncalls == 0 && activity == 0 && down_bytes[0] == 0 && changed[0] == 0);
}

int main(void)
{
    test_init();
    test_guard();
    test_buttons_1_2();
    test_button_0();
    test_factory_reset();
    test_unsupported();
    test_failures();
    test_null();
    puts("lumi_buttons: ok");
    return 0;
}
