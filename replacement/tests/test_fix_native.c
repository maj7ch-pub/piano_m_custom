/* c2.2.0 (LUMI_FIX_NATIVE, docs/fixes/v2-6.md): the owner's custom program native in the
 * firmware, without the LittleFoot VM. Built as the c2.2.0 image is (LUMI_FIXES with
 * LUMI_FIX_NATIVE), and by tools/test_host.py once more with each of its two parts off:
 *   LUMI_NATIVE_FRAME_RATE   the keys' press and move every frame, straight to the program
 *                            when nothing waits before them; the expression slewed per frame
 *                            and its sends paced by value and time;
 *   LUMI_NATIVE_SCRIPT_FIXES the program's own bugs fixed.
 * For each, the new behaviour with the part on and the program's (as under the VM) with it off.
 * scripts/native_diff.py shows the port equal to the VM running the program with both off.
 */
#include "../src/lumi_vm_core.h"
#include "lumi_consumer.h"
#include "lumi_fix.h"
#include "lumi_frame.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#if !LUMI_FIX_NATIVE
#error "built with -DLUMI_FIX_NATIVE=1 (tools/test_host.py)"
#endif

#define AT(address) (vm.image[(address) - LUMI_VM_OBJECT])

/* The program's arrays on its heap (lumi_custom.c), 24 words each. */
enum { CHANNEL, AT_CURRENT, AT_GOAL, BEND_CURRENT, BEND_GOAL, LOOP_TIMES, LANES, VELOCITIES, NOTES };

static lumi_vm vm;
static lumi_keys keys;
static lumi_config config;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_topology topology;
static lumi_midi_in in;
static lumi_store store;
static lumi_consumer consumer;
static lumi_midi_out_config route;
static lumi_queue usb, nordic;
static uint8_t usb_bytes[4096], nordic_bytes[4096], board = 11;
static uint8_t area[LUMI_STORE_SIZE];

static uint32_t flash_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)address;
    (void)size;
    return 0;
}

static uint32_t store_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t k = address - LUMI_STORE_BASE, value = 0;
    unsigned int i;

    (void)context;
    if (k >= LUMI_STORE_SIZE || size > LUMI_STORE_SIZE - k)
        return 0;
    for (i = 0; i < size; ++i)
        value |= (uint32_t)area[k + i] << 8 * i;
    return value;
}

static void store_write(void *context, uint32_t address, uint32_t value)
{
    uint32_t k = address - LUMI_STORE_BASE;
    unsigned int i;

    (void)context;
    if (k < LUMI_STORE_SIZE && !(k & 3u))
        for (i = 0; i < 4; ++i)
            area[k + i] &= (uint8_t)(value >> 8 * i);
}

static void store_trap(void *context)
{
    (void)context;
    assert(!"store trap");
}

static uint32_t timer(void *context)
{
    (void)context;
    return 0;
}

static void refresh(void *context)
{
    (void)context;
}

static void stop(int status)
{
    (void)status;
    assert(!"unexpected frame refusal");
}

static const lumi_midi_in_bus flash_bus = {NULL, flash_read, NULL};
static const lumi_midi_in_env in_env = {.bus = &flash_bus};
static const lumi_store_bus store_bus = {NULL, store_read, store_write, store_trap};
static const lumi_vm_hooks hooks = {NULL, timer, refresh};
static lumi_vm_env env = {&out, &route, &chord, &config, &keys, consumer.pairs,
                          &topology, &in, &in_env, &store, &hooks, 0};
static const lumi_frame_binding binding = {&vm, &env, &board, stop};

/* ---------------------------------------------------------------- the MIDI sent */

typedef struct {
    uint32_t tick;
    uint8_t status, a, b;
} midi;

static midi sent[8192];
static unsigned int count;

/* The channel messages out of the Nordic's ring (USB is off): 4-byte packets, CIN 8..14. */
static void collect(void)
{
    uint8_t p[4];

    while (lumi_queue_used(&nordic) >= 4) {
        lumi_queue_read(&nordic, p, sizeof p);
        if ((p[0] & 15) >= 8 && (p[0] & 15) <= 14) {
            assert(count < sizeof sent / sizeof sent[0]);
            sent[count].tick = env.tick;
            sent[count].status = p[1];
            sent[count].a = p[2];
            sent[count].b = p[3];
            ++count;
        }
    }
    assert(lumi_queue_used(&usb) == 0);
}

/* Messages of a kind (the status's high nibble) since index from, for note (or any: -1). */
static unsigned int kind_count(unsigned int from, uint8_t kind, int note)
{
    unsigned int i, n = 0;

    for (i = from; i < count; ++i)
        if ((sent[i].status & 0xF0) == kind && (note < 0 || sent[i].a == note))
            ++n;
    return n;
}

/* ---------------------------------------------------------------- running */

/* Power on with config items set (id, value pairs), as the native_diff fixture's boot: the
 * empty store, the boot load (no program: Block Config slot 0), then the program's initialise.
 * The items are set before it, as a stored Block Config would leave them. */
static void boot(const int32_t *items, unsigned int n)
{
    const float references[3] = {0};
    unsigned int i;

    memset(&vm, 0, sizeof vm);
    memset(&keys, 0, sizeof keys);
    memset(&config, 0, sizeof config);
    memset(&chord, 0, sizeof chord);
    memset(&out, 0, sizeof out);
    memset(&topology, 0, sizeof topology);
    memset(&in, 0, sizeof in);
    memset(&store, 0, sizeof store);
    memset(&consumer, 0, sizeof consumer);
    env.tick = 0;
    count = 0;
    vm.repaint = 2;
    in.mode = 5;
    lumi_consumer_init(&consumer);
    lumi_keys_config_defaults(&keys.config);
    lumi_queue_init(&usb, usb_bytes, sizeof usb_bytes);
    lumi_queue_init(&nordic, nordic_bytes, sizeof nordic_bytes);
    lumi_midi_out_init(&out, &usb, &nordic, &chord);
    lumi_midi_out_config_defaults(&route);
    lumi_topology_init(&topology);
    lumi_vm_init(&vm);
    AT(VM_SLOT) = 0xFF;
    lumi_midi_in_init_rpn(&in);
    lumi_chord_init(&chord);
    memset(area, 0xFF, sizeof area);
    lumi_store_init(&store, &store_bus);
    lumi_store_boot_erase(&store);
    lumi_config_init(&config);
    assert(lumi_vm_boot_load(&vm, &env, NULL, NULL) == LUMI_KEYS_OK);
    assert(lumi_keys_init(&keys, &keys.config, references) == LUMI_KEYS_OK);
    assert(AT(VM_SLOT) == 0 && AT(VM_ENABLED) != 0 && AT(VM_INIT) != 0);
    for (i = 0; i < n; ++i) {
        lumi_config_table_range(&config.table, (uint32_t)items[2 * i], -16384, 16384);
        lumi_config_table_set(&config.table, (uint32_t)items[2 * i], items[2 * i + 1]);
    }
    assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
    assert(AT(VM_INIT) == 0 && vm.custom.fault == 0);
    for (i = 0; i < n; ++i)
        assert(lumi_config_table_value(&config.table, (uint32_t)items[2 * i]) == items[2 * i + 1]);
    collect();
    count = 0;
}

/* ms milliseconds of the 2 kHz VM task, the lighting task's zeroing every 40 ms. */
static void run(unsigned int ms)
{
    while (ms-- > 0) {
        ++env.tick;
        if (env.tick % 40 == 0)
            vm.repaint = 0;
        assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
        assert(lumi_vm_task(&vm, &env) == LUMI_KEYS_OK);
        collect();
    }
}

/* A key callback as the frame makes it (lumi_frame.c's emit): with the frame rate, straight
 * to the program when nothing waits; else onto the queue. */
static void key(uint32_t id, uint32_t index, uint32_t b, uint32_t d)
{
#if LUMI_NATIVE_FRAME_RATE
    lumi_vm_call c;

    assert(lumi_vm_begin(&c, &vm, &env));
    if (lumi_native_key(&c, id, index, b, d)) {
        assert(c.status == LUMI_KEYS_OK);
        collect();
        return;
    }
#endif
    assert(lumi_vm_queue(&vm, id, index, b, d) == LUMI_KEYS_OK);
}

static void button(uint32_t index, uint32_t down)
{
    assert(lumi_vm_queue(&vm, 4, index, down, 0) == LUMI_KEYS_OK);
}

static int32_t heap(unsigned int array, unsigned int index)
{
    return vm.custom.heap[LUMI_CUSTOM_KEYS * array + index];
}

/* Full pressure as the program scales it with its default range 1..127: (127 - 1) * 127 *
 * floor(2^20 / 126) is just short of 127 * 2^20, so 126 (as under the VM). */
#define FULL 126

/* Mode 0: MPE, pitch, pressure, poly pressure. */
static const int32_t MPE_POLY[] = {101, 1, 102, 1, 103, 1, 72, 1};

/* ---------------------------------------------------------------- the frame rate */

#if LUMI_NATIVE_FRAME_RATE
/* The sends of a stream (kind, and the note for poly pressure, or -1) since from, its value
 * changing every frame until it settles: each a value the stream had not sent last, spacing ms
 * after the stream's previous send, as soon as its pacing allows; the last the given value.
 * Returns how many. */
static unsigned int paced(unsigned int from, uint8_t kind, int note, uint32_t spacing, int32_t last)
{
    unsigned int i, n = 0;
    int32_t value = -1, previous = -1;
    uint32_t at = 0;

    for (i = from; i < count; ++i) {
        if ((sent[i].status & 0xF0) != kind || (note >= 0 && sent[i].a != note))
            continue;
        value = kind == 0xE0 ? sent[i].a | sent[i].b << 7 : kind == 0xD0 ? sent[i].a : sent[i].b;
        if (n > 0) {
            assert(value != previous);
            assert(sent[i].tick - at == spacing);
        }
        previous = value;
        at = sent[i].tick;
        ++n;
    }
    assert(n > 0 && value == last);
    return n;
}

/* A key held at full pressure, for ms: its press and move every frame (a millisecond). */
static void hold(const unsigned int *held, unsigned int n, unsigned int ms, uint32_t pressure, uint32_t bend)
{
    unsigned int i;

    while (ms-- > 0) {
        run(1);
        for (i = 0; i < n; ++i) {
            key(10, held[i], pressure, 100);
            key(11, held[i], bend, pressure);
        }
    }
}

/* Poly pressure: one value, sent once it differs, 11 ms apart with one key held (3 a key
 * held + 8), 17 with three, 20 at most; the strike's own sends unpaced. */
static void test_poly_pacing(void)
{
    static const unsigned int one[] = {5}, three[] = {0, 9, 19}, six[] = {0, 4, 9, 13, 18, 23};
    unsigned int from, i, n;

    boot(MPE_POLY, 4);
    key(9, 5, 0, 100);
    /* The note, its pressure 0, its bend centred. */
    assert(count == 3 && sent[0].status >> 4 == 9 && sent[0].a == 53);
    assert(sent[1].status >> 4 == 0xA && sent[1].a == 53 && sent[1].b == 0);
    assert(sent[2].status >> 4 == 0xE && sent[2].a == 0 && sent[2].b == 0x40);
    hold(one, 1, 300, 127, 8192);
    n = paced(0, 0xA0, 53, 11, FULL);
    assert(n >= 4 && n <= 300 / 11 + 2);
    assert(kind_count(0, 0xE0, -1) == 1); /* the bend stays centred: sent once, at the strike */
    /* Settled for long (an unchanged value is no send, and does not restart the pacing): a
     * change goes out in its first frame. */
    from = count;
    hold(one, 1, 1, 64, 8192);
    assert(kind_count(from, 0xA0, 53) == 1 && sent[from].tick == env.tick);

    boot(MPE_POLY, 4);
    for (i = 0; i < 3; ++i)
        key(9, three[i], 0, 100);
    from = count;
    hold(three, 3, 300, 127, 8192);
    for (i = 0; i < 3; ++i)
        (void)paced(from, 0xA0, (int)(48 + three[i]), 17, FULL);

    boot(MPE_POLY, 4);
    for (i = 0; i < 6; ++i)
        key(9, six[i], 0, 100);
    from = count;
    hold(six, 6, 300, 127, 8192);
    for (i = 0; i < 6; ++i)
        (void)paced(from, 0xA0, (int)(48 + six[i]), 20, FULL);
}

/* The bend slewed every frame: never further between sends than the throttle's rate allows
 * over the time between them, paced, and at its goal at the end. */
static void test_bend_slew(void)
{
    static const unsigned int one[] = {5};
    unsigned int i, n = 0;
    int32_t previous = 8192, value;
    uint32_t at = 0;

    boot(MPE_POLY, 4);
    key(9, 5, 0, 100);
    at = env.tick;
    hold(one, 1, 400, 64, 16383);
    assert(paced(0, 0xE0, -1, 11, 16383) >= 10);
    for (i = 0; i < count; ++i) {
        if (sent[i].status >> 4 != 0xE)
            continue;
        value = sent[i].a | sent[i].b << 7;
        assert(value - previous <= (int32_t)((sent[i].tick - at) * (uint32_t)vm.custom.bend_rate / 256u) + 1);
        previous = value;
        at = sent[i].tick;
        ++n;
    }
    assert(n >= 10);

    /* The first press and move come after the strike's holdoff (130 frames or more): that
     * step is the throttle's 60 ms worth, not the whole pause's, and goes out at once. */
    boot(MPE_POLY, 4);
    key(9, 5, 0, 100);
    run(150);
    i = count;
    hold(one, 1, 1, 64, 16383);
    assert(kind_count(i, 0xE0, -1) == 1);
    while (sent[i].status >> 4 != 0xE)
        ++i;
    assert((sent[i].a | sent[i].b << 7) == (8192 * 256 + 60 * vm.custom.bend_rate) >> 8);
}

/* Channel pressure: the leading key's, paced on its channel. */
static void test_channel_pacing(void)
{
    static const int32_t mpe_channel[] = {101, 1, 102, 1, 103, 1, 72, 2};
    static const unsigned int one[] = {5};

    unsigned int i;

    boot(mpe_channel, 4);
    key(9, 5, 0, 100);
    hold(one, 1, 300, 127, 8192);
    assert(kind_count(0, 0xA0, -1) == 1); /* the strike's own */
    (void)paced(0, 0xD0, -1, 11, FULL);
    /* Nothing sent on the channel yet: the first at once, in the first frame. */
    for (i = 0; sent[i].status >> 4 != 0xD; ++i)
        ;
    assert(sent[i].tick == 1);
}

/* A strike on a settings page draws: its LEDs go out in the frame (lumi_native_key commits
 * after keyStrike), not at the next repaint. */
static void test_strike_commits(void)
{
    uint32_t before[2][LUMI_MIDI_IN_LEDS];

    boot(NULL, 0);
    button(1, 1);
    button(2, 1);
    run(200);
    assert(vm.custom.config_armed == 1);
    memcpy(before, in.leds, sizeof before);
    key(9, 20, 0, 100);
    assert(memcmp(before, in.leds, sizeof before) != 0);
}

/* A second press and move in the same millisecond: no step, nothing sent. */
static void test_same_millisecond(void)
{
    static const unsigned int one[] = {5};
    int32_t bend, pressure;
    unsigned int before;

    boot(MPE_POLY, 4);
    key(9, 5, 0, 100);
    hold(one, 1, 30, 127, 16383);
    bend = heap(BEND_CURRENT, 5);
    pressure = heap(AT_CURRENT, 5);
    before = count;
    key(10, 5, 127, 100);
    key(11, 5, 16383, 127);
    assert(heap(BEND_CURRENT, 5) == bend && heap(AT_CURRENT, 5) == pressure && count == before);
    assert(heap(LOOP_TIMES, 5) == (int32_t)env.tick);
}

/* A strike's sends are the program's, unpaced: struck again 1 ms after its lift, while its
 * bend was still slewing (sent within the last 11 ms), the key's note, pressure 0 and centred
 * bend go out at once; its pressure is then paced from there. */
static void test_strike_unpaced(void)
{
    static const unsigned int one[] = {5};
    unsigned int from, i;
    uint32_t struck, bent = 0;

    boot(MPE_POLY, 4);
    key(9, 5, 0, 100);
    hold(one, 1, 100, 127, 16383);
    key(12, 5, 0, 64);
    run(1);
    from = count;
    for (i = 0; i < from; ++i)
        if (sent[i].status >> 4 == 0xE)
            bent = sent[i].tick;
    struck = env.tick;
    assert(struck - bent < 11);
    key(9, 5, 0, 100);
    assert(count == from + 3 && sent[from].status >> 4 == 9 && sent[from].a == 53);
    assert(sent[from + 1].status >> 4 == 0xA && sent[from + 1].b == 0 && sent[from + 1].tick == struck);
    assert(sent[from + 2].status >> 4 == 0xE && sent[from + 2].a == 0 && sent[from + 2].b == 0x40 &&
           sent[from + 2].tick == struck);
    hold(one, 1, 100, 127, 8192);
    assert(paced(from + 1, 0xA0, 53, 11, FULL) >= 3);
}

/* With both throttles 0 the program's loop is off: keyPress and keyMove send straight, paced. */
static void test_loop_off_pacing(void)
{
    unsigned int from, ms;

    boot(MPE_POLY, 4);
    lumi_config_table_set(&config.table, 68, 0);
    lumi_config_table_set(&config.table, 71, 0);
    run(900); /* the program reads its config every 20th repaint */
    assert(vm.custom.event_loop_off == 1);
    key(9, 5, 0, 100);
    from = count;
    for (ms = 0; ms < 200; ++ms) {
        run(1);
        key(10, 5, ms < 127 ? ms + 1 : 127, 100);
        key(11, 5, 8192 + 40 * (ms < 100 ? ms : 100), 64);
    }
    (void)paced(from, 0xA0, 53, 11, FULL);
    (void)paced(from, 0xE0, -1, 11, 8192 + 40 * 100 * 16 > 16383 ? 16383 : 8192 + 40 * 100 * 16);
}

/* lumi_frame.c: a struck key from the frame goes straight to the program (its note out in the
 * frame, nothing queued); behind a waiting event it waits its turn. */
static void frames(unsigned int n)
{
    while (n-- > 0) {
        ++env.tick;
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
        collect();
    }
}
#endif

/* The keys' callbacks: press and move every 20 held frames, or every frame at frame rate.
 * The program disabled, so that they wait in its queue, counted. */
static void test_held_cadence(void)
{
    unsigned int frame, queued, first = 0, calls = 0;

    boot(NULL, 0);
    lumi_config_table_set(&config.table, 15, 1);
    lumi_config_table_set(&config.table, 16, 80);
    consumer.packet.index = 11;
    consumer.packet.bit = 4;
    consumer.frames = 47;
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 1800.0f;
    AT(VM_ENABLED) = 0;
    for (frame = 0; frame < 400; ++frame) {
        ++env.tick;
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
        queued = AT(VM_C + CTX_COUNT);
        AT(VM_C + CTX_COUNT) = 0;
        if (queued == 0)
            continue;
        if (AT(VM_EVENTS + 16 * ((AT(VM_C + CTX_HEAD) + queued - 1) & 0x7F) + 12) == 9) {
            assert(queued == 1); /* the strike */
        } else {
            assert(queued == 2);
            if (first == 0)
                first = frame;
            ++calls;
        }
        AT(VM_C + CTX_HEAD) = (uint8_t)(AT(VM_C + CTX_HEAD) + queued);
    }
    assert(first > 100);
#if LUMI_NATIVE_FRAME_RATE
    assert(calls == 400 - first);
#else
    assert(calls == (400 - first + 19) / 20);
#endif
}

static void test_frame_dispatch(void)
{
    unsigned int frame;

    boot(NULL, 0);
    lumi_config_table_set(&config.table, 15, 1);
    lumi_config_table_set(&config.table, 16, 80);
    consumer.packet.index = 11;
    consumer.packet.bit = 4;
    consumer.frames = 47;
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 1800.0f;
    for (frame = 0; frame < 6; ++frame) {
        ++env.tick;
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
        collect();
    }
#if LUMI_NATIVE_FRAME_RATE
    /* The strike, in the frame: its note out, nothing queued. */
    assert(AT(VM_C + CTX_COUNT) == 0 && count >= 1 && sent[0].status >> 4 == 9 && sent[0].a == 48 &&
           sent[0].b == 80 && heap(NOTES, 0) == 48);
    /* Released, then struck again behind a waiting button: queued after it, in order. */
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 0.0f;
    frames(80); /* 49 quiet frames, then the lift */
    assert(heap(NOTES, 0) == -1 && kind_count(0, 0x80, 48) == 1);
    button(3, 1);
    count = 0;
    consumer.pairs[0].side[0] = consumer.pairs[0].side[1] = 1800.0f;
    for (frame = 0; frame < 40 && AT(VM_C + CTX_COUNT) < 2; ++frame) {
        ++env.tick;
        assert(lumi_frame_keys((void *)&binding, &consumer) == LUMI_KEYS_OK);
    }
    assert(AT(VM_C + CTX_COUNT) == 2 && AT(VM_EVENTS + 16 * ((AT(VM_C + CTX_HEAD) + 1) & 0x7F) + 12) == 9);
    collect();
    assert(count == 0 && heap(NOTES, 0) == -1);
    run(1);
    assert(AT(VM_C + CTX_COUNT) == 0 && kind_count(0, 0x90, 48) == 1 && heap(NOTES, 0) == 48);

    /* After a factory reset the program's initialise is due: a key waits for it. */
    {
        lumi_vm_call c;

        assert(lumi_vm_begin(&c, &vm, &env));
        lumi_vm_factory_reset(&c);
        assert(c.status == LUMI_KEYS_OK && AT(VM_INIT) != 0 && AT(VM_ENABLED) != 0);
    }
    collect();
    count = 0;
    key(9, 7, 0, 100);
    collect();
    assert(AT(VM_C + CTX_COUNT) == 1 && count == 0);
    run(1);
    assert(AT(VM_INIT) == 0 && kind_count(0, 0x90, 55) == 1 && heap(NOTES, 7) == 55);
#else
    /* The strike waits in the queue for the VM task, as under the VM. */
    assert(AT(VM_C + CTX_COUNT) == 1 && count == 0 && heap(NOTES, 0) == -1);
    run(1);
    assert(AT(VM_C + CTX_COUNT) == 0 && kind_count(0, 0x90, 48) == 1 && heap(NOTES, 0) == 48);
#endif
}

/* ---------------------------------------------------------------- the program's bugs */

/* The octave past its range: the program kept counting past the config's clamp, so that the
 * way back took as many presses again. Fixed: the clamped octave. */
static void test_octave_clamp(void)
{
    unsigned int i;

    boot(NULL, 0);
    for (i = 0; i < 6; ++i) {
        button(1, 1);
        button(1, 0);
    }
    button(2, 1);
    button(2, 0);
    run(1);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(lumi_config_table_value(&config.table, 4) == -3 && vm.custom.current_octave == -3);
#else
    assert(lumi_config_table_value(&config.table, 4) == -4 && vm.custom.current_octave == -5);
#endif
    /* Within the range, as before. */
    button(2, 1);
    button(2, 0);
    run(1);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(lumi_config_table_value(&config.table, 4) == -2);
#else
    assert(lumi_config_table_value(&config.table, 4) == -4); /* -4 again: one press lost */
#endif
}

/* A key whose note lies past MIDI's 127: the program sent the note's low 7 bits. Fixed: the key
 * does nothing. Note 127 itself plays. */
static void test_note_range(void)
{
    static const int32_t high[] = {4, 5};

    boot(high, 1);
    assert(vm.custom.current_octave == 5);
    key(9, 19, 0, 100); /* 48 + 60 + 19 = 127 */
    run(1);
    assert(kind_count(0, 0x90, 127) == 1 && heap(NOTES, 19) == 127);
    count = 0;
    key(9, 23, 0, 100); /* 131 */
    run(1);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(count == 0 && heap(NOTES, 23) == -1);
#else
    assert(kind_count(0, 0x90, -1) == 1 && heap(NOTES, 23) == 131);
#endif
}

/* keyPress's (z - min) * 127 * (2^20 / range) overflowed 32 bits for a narrow range: full
 * pressure read as none. Fixed: in 64 bits. */
static void test_pressure_product(void)
{
    static const int32_t narrow[] = {101, 1, 102, 1, 103, 1, 72, 1, 66, 1, 67, 2};

    boot(narrow, 6);
    key(9, 5, 0, 100);
    run(1);
    key(10, 5, 2, 100);
    run(1);
    assert(heap(AT_GOAL, 5) == 127);
    key(10, 5, 1, 100);
    run(1);
    assert(heap(AT_GOAL, 5) == 0);
    key(10, 5, 127, 100);
    run(1);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(heap(AT_GOAL, 5) == 127);
#else
    assert(heap(AT_GOAL, 5) == 0);
#endif
}

/* keyMove's (|d| - min) * 8192 * (2^17 / range), the same for the bend. */
static void test_bend_product(void)
{
    static const int32_t narrow[] = {101, 1, 102, 1, 103, 1, 72, 1, 69, 0, 70, 1};

    boot(narrow, 6);
    key(9, 5, 0, 100);
    run(1);
    key(11, 5, 8192, 0);
    run(1);
    assert(heap(BEND_GOAL, 5) == 8192);
    key(11, 5, 16383, 0);
    run(1);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(heap(BEND_GOAL, 5) == 16383);
#else
    assert(heap(BEND_GOAL, 5) == 8192);
#endif
}

/* With the loop off, keyMove left the key's loop time at its strike: turning the loop on (a
 * throttle above 0) then lifted every key held longer than half a second as stuck. Fixed: the
 * time kept. */
static void test_loop_time(void)
{
    unsigned int ms;

    boot(MPE_POLY, 4);
    lumi_config_table_set(&config.table, 68, 0);
    lumi_config_table_set(&config.table, 71, 0);
    run(900);
    assert(vm.custom.event_loop_off == 1);
    key(9, 5, 0, 100);
    for (ms = 0; ms < 1800; ++ms) {
        if (ms == 700)
            lumi_config_table_set(&config.table, 68, 10);
        run(1);
        key(10, 5, 64, 100);
        key(11, 5, 8192, 64);
    }
    assert(vm.custom.event_loop_off == 0);
#if LUMI_NATIVE_SCRIPT_FIXES
    assert(kind_count(0, 0x80, -1) == 0 && heap(NOTES, 5) == 53);
#else
    assert(kind_count(0, 0x80, 53) == 1 && heap(NOTES, 5) == -1);
#endif
}

int main(void)
{
    test_held_cadence();
    test_frame_dispatch();
#if LUMI_NATIVE_FRAME_RATE
    test_poly_pacing();
    test_bend_slew();
    test_channel_pacing();
    test_same_millisecond();
    test_strike_unpaced();
    test_strike_commits();
    test_loop_off_pacing();
#endif
    test_octave_clamp();
    test_note_range();
    test_pressure_product();
    test_bend_product();
    test_loop_time();
    printf("fix_native: frame rate %d (cadence, dispatch%s), script fixes %d (octave, note range, "
           "pressure and bend products, loop time) pass\n",
           LUMI_NATIVE_FRAME_RATE, LUMI_NATIVE_FRAME_RATE ? ", pacing, slew, strike" : "",
           LUMI_NATIVE_SCRIPT_FIXES);
    return 0;
}
