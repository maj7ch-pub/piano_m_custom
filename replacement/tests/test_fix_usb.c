/* The USB device's, scheduler's, consumer's and lighting's fixes (docs/fixes/usb.md), built
 * with LUMI_FIXES: per entry, the faulty input's new result and a well-formed neighbour's,
 * which is stock's. The register model is tests/test_lumi_usb.c's. */
#include "lumi_consumer.h"
#include "lumi_fix.h"
#include "lumi_lighting.h"
#include "lumi_usb.h"

/* The scheduler is not among the live application's sources. */
#include "../src/lumi_sched.c"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CORE 0x40040000u
#define GRSTCTL 0x010u
#define GINTSTS 0x014u
#define GRXSTSP 0x020u
#define DAINT 0x818u
#define DAINTMSK 0x81Cu
#define DIEPINT(n) (0x908u + 0x20u * (n))
#define DIEPTSIZ(n) (0x910u + 0x20u * (n))
#define DOEPINT(n) (0xB08u + 0x20u * (n))
#define DOEPTSIZ(n) (0xB10u + 0x20u * (n))
#define FIFO(n) (0x1000u + 0x1000u * (n))

typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access trace[1024];
static unsigned int traced;
static uint32_t addresses[160], values[160];
static unsigned int registers;
static uint32_t statuses[8], words[32];
static unsigned int status_n, status_at, word_n, word_at;

static uint32_t *reg(uint32_t address)
{
    unsigned int i;

    for (i = 0; i < registers; ++i)
        if (addresses[i] == address)
            return &values[i];
    assert(registers < sizeof addresses / sizeof addresses[0]);
    addresses[registers] = address;
    values[registers] = 0;
    return &values[registers++];
}

static int is_fifo(uint32_t address)
{
    return address >= CORE + FIFO(0) && address < CORE + 0x20000u;
}

static void record(char kind, uint32_t address, uint32_t value)
{
    if (traced < sizeof trace / sizeof trace[0]) {
        trace[traced].kind = kind;
        trace[traced].address = address;
        trace[traced].value = value;
    }
    ++traced;
}

static uint32_t model_read(void *context, uint32_t address)
{
    uint32_t value;

    (void)context;
    if (address == CORE + GRXSTSP) {
        assert(status_at < status_n);
        value = statuses[status_at++];
    } else if (is_fifo(address)) {
        assert(word_at < word_n);
        value = words[word_at++];
    } else if (address == CORE + GRSTCTL) {
        value = (*reg(address) & ~0x80000031u) | 0x80000000u;
    } else {
        value = *reg(address);
    }
    record('r', address, value);
    return value;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    if (!is_fifo(address))
        *reg(address) = value;
    record('w', address, value);
}

static void model_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    record('b', address, value);
}

static void usb_wait(void *context, uint32_t ticks)
{
    (void)context;
    (void)ticks;
}

static int usb_input(void *context, lumi_queue *ring)
{
    (void)context;
    (void)ring;
    return LUMI_KEYS_OK;
}

static uint32_t base = CORE;
static uint8_t connected;
static uint32_t word;
static lumi_queue usb_nordic;
static uint8_t usb_nordic_buffer[64];
static const lumi_usb_bus usb_bus = {NULL, model_read, model_write, model_write_byte};
static const lumi_usb_hooks usb_hooks = {NULL, usb_wait, usb_input};
static const lumi_usb_env usb_env = {&base, &connected, &word, &usb_nordic, &usb_bus, &usb_hooks};
static lumi_usb usb;

static void set(uint32_t offset, uint32_t value)
{
    *reg(CORE + offset) = value;
}

static void store16(uint8_t *at, uint16_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static void store32(uint8_t *p, uint32_t value)
{
    store16(p, (uint16_t)value);
    store16(p + 2, (uint16_t)(value >> 16));
}

/* How often the trace holds kind at address (value too, unless ~0). */
static unsigned int seen(char kind, uint32_t address, uint32_t value)
{
    unsigned int i, n = 0;

    assert(traced <= sizeof trace / sizeof trace[0]);
    for (i = 0; i < traced; ++i)
        if (trace[i].kind == kind && trace[i].address == address && (value == ~0u || trace[i].value == value))
            ++n;
    return n;
}

/* The accesses outside the core's registers. */
static unsigned int outside(void)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced; ++i)
        if (trace[i].address - CORE >= 0x20000u)
            ++n;
    return n;
}

static void receive_status(uint32_t status)
{
    if (status_at == status_n)
        status_at = status_n = 0;
    assert(status_n < sizeof statuses / sizeof statuses[0]);
    statuses[status_n++] = status;
}

static void receive_word(uint32_t value)
{
    if (word_at == word_n)
        word_at = word_n = 0;
    assert(word_n < sizeof words / sizeof words[0]);
    words[word_n++] = value;
}

static int irq(uint32_t gintsts)
{
    set(GINTSTS, gintsts);
    traced = 0;
    return lumi_usb_irq(&usb, &usb_env);
}

/* A SETUP packet through RXFLVL, then its request through OEPINT. */
static int request(uint32_t w0, uint32_t w1)
{
    receive_status(8u << 4 | 6u << 17);
    receive_word(w0);
    receive_word(w1);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    set(DAINT, 0x10000u);
    set(DOEPINT(0), 8);
    return irq(0x80000u);
}

/* XFRC on IN endpoint ep. */
static int transfer_done(uint32_t ep)
{
    set(DAINT, 1u << ep);
    set(DIEPINT(ep), 1);
    return irq(0x40000u);
}

/* Boot, main's set-up and a bus reset. */
static void usb_boot(void)
{
    registers = traced = 0;
    status_n = status_at = word_n = word_at = 0;
    connected = 1;
    word = 0;
    lumi_queue_init(&usb_nordic, usb_nordic_buffer, sizeof usb_nordic_buffer);
    lumi_usb_init(&usb);
    set(0x028u, 0x02000200u); /* HNPTXFSIZ */
    set(0x104u, 0x02000400u); /* DIEPTXF1 */
    assert(lumi_usb_start(&usb, &usb_env) == LUMI_KEYS_OK);
    assert(irq(0x1000u) == LUMI_KEYS_OK);
}

/* U9: a wLength from 0x8000 is a length, not a negative one: the descriptor goes whole and
 * nothing after it. Stock sends wLength's low byte: for 0x80FF 0xFF bytes, past the device
 * descriptor and the table (the replica: LUMI_KEYS_UNSUPPORTED at the second packet). */
static void test_u9_wlength_unsigned(void)
{
    usb_boot();
    assert(LUMI_FIX_U9);
    assert(request(0x01000680u, 0x80FF0000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80012u) == 1 && usb.ep0_left == (uint16_t)(0x12 - 0x40));
    assert(transfer_done(0) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DOEPTSIZ(0), 0x2000000u) == 1 && seen('w', CORE + DIEPTSIZ(0), ~0u) == 0);
    /* 0x8000: the descriptor, where stock sends a zero-length packet. */
    assert(request(0x01000680u, 0x80000000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80012u) == 1);
    /* 0xFFFF for the configuration: its 0x52 bytes in two packets, where stock sends 0xFF. */
    assert(request(0x02000680u, 0xFFFF0000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80040u) == 1 && usb.ep0_left == 0x12);
    assert(transfer_done(0) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80012u) == 1 && (usb.ep0_left & 0x8000u) != 0);
    /* The neighbours, stock's: wLength below the descriptor's length cuts it, above sends it. */
    assert(request(0x01000680u, 0x00080000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80008u) == 1);
    assert(request(0x02000680u, 0x7FFF0000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80040u) == 1 && usb.ep0_left == 0x12);
    assert(request(0x03020680u, 0x00FF0409u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80021u) == 1);
}

/* U19: an endpoint number past the tables, which the core gives only when it fails: nothing
 * is read or written at an address taken from past a table, and the handler returns. */
static void test_u19_endpoints_past_the_tables(void)
{
    uint8_t event[4];
    unsigned int ep;

    usb_boot();
    assert(LUMI_FIX_U19);
    /* OUT data for endpoint 3: dropped by the receive flush, as data without room is. */
    receive_status(3u | 4u << 4 | 2u << 17);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + GRSTCTL, 0x10u) == 1 && outside() == 0 && word_at == word_n);
    assert(lumi_queue_used(&usb.rings[0]) == 0 && lumi_queue_used(&usb.rings[1]) == 0);
    /* A SETUP packet for endpoint 4: read, not counted. */
    receive_status(4u | 8u << 4 | 6u << 17);
    receive_word(0x11111111u);
    receive_word(0x22222222u);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(usb.setup_fifo[0] == 0x11111111u && usb.setup_fifo[1] == 0x22222222u && outside() == 0);
    /* IN and OUT endpoint interrupts 4..15: left alone. */
    set(DAINTMSK, 0xFFFFFFFFu);
    for (ep = 4; ep < 16; ++ep) {
        set(DAINT, 1u << ep);
        assert(irq(0x40000u) == LUMI_KEYS_OK && outside() == 0);
        assert(seen('r', CORE + DIEPINT(ep), ~0u) == 0 && seen('w', CORE + DIEPINT(ep), ~0u) == 0);
        set(DAINT, 0x10000u << ep);
        set(DOEPINT(ep), 0xB);
        assert(irq(0x80000u) == LUMI_KEYS_OK && outside() == 0);
        assert(seen('w', CORE + DOEPINT(ep), ~0u) == 0);
    }
    /* IN 3, in the table but past the data table and the counts: its flags are cleared, no
     * count is read or changed. */
    set(DAINT, 1u << 3);
    set(DIEPINT(3), 0x81);
    set(0x834u, 1u << 3); /* DIEPEMPMSK */
    assert(irq(0x40000u) == LUMI_KEYS_OK && outside() == 0);
    assert(usb.pending[0] == 0xFFFFu && usb.pending[1] == 0xFFFFu && usb.ep0_left == 0xFFFFu);
    /* The neighbour, stock's: OUT 1's four bytes reach its ring. */
    set(DAINTMSK, 0);
    receive_status(1u | 4u << 4 | 2u << 17);
    receive_word(0x00403C09u);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[0]) == 4 && seen('w', CORE + GRSTCTL, ~0u) == 0);
    lumi_queue_read(&usb.rings[0], event, 4);
    assert(event[0] == 0x09 && event[1] == 0x3C && event[2] == 0x40 && event[3] == 0);
}

static void sched_task(void *context)
{
    (void)context;
}

/* B16: with the ten slots taken a registration is refused: stock writes the task past the
 * table, into the contexts, and the countdown into the count and the flags. */
static void test_b16_table_full(void)
{
    lumi_sched sched, before;
    unsigned int i;

    assert(LUMI_FIX_B16);
    lumi_sched_init(&sched);
    /* Stock's: the next index each time, the tenth included. */
    for (i = 0; i < LUMI_SCHED_TASKS; ++i)
        assert(lumi_sched_register(&sched, 10 + i, sched_task, &sched) == i);
    assert(sched.count == LUMI_SCHED_TASKS && sched.task[9] == sched_task && sched.context[9] == &sched);
    before = sched;
    assert(lumi_sched_register(&sched, 1, sched_task, NULL) == LUMI_SCHED_TASKS);
    assert(memcmp(&sched, &before, sizeof sched) == 0);
    /* A count past the table, which only a stray write makes, is refused as well. */
    sched.count = 200;
    before = sched;
    assert(lumi_sched_register(&sched, 1, sched_task, NULL) == LUMI_SCHED_TASKS);
    assert(memcmp(&sched, &before, sizeof sched) == 0);
}

#define ACK (0x2000400Cu - LUMI_VM_OBJECT)
#define INITIALISE (0x20004013u - LUMI_VM_OBJECT)

static lumi_consumer consumer;
static lumi_scan scan;
static lumi_topology topology;
static lumi_config config;
static lumi_vm vm;
static lumi_midi_in in;
static lumi_keys keys;
static lumi_sensor_pair sides[LUMI_SENSOR_KEYS];
static int frames_seen;

static int on_frame(void *context, lumi_consumer *c)
{
    (void)context;
    assert(c == &consumer);
    ++frames_seen;
    return LUMI_KEYS_OK;
}

static int on_send(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    (void)message;
    assert(length <= LUMI_PACKET_LARGE_SIZE);
    return LUMI_KEYS_OK;
}

static const lumi_consumer_hooks consumer_hooks = {NULL, on_frame, on_send};
static lumi_consumer_env consumer_env = {&scan, &topology, &config, &vm, &in, &keys, sides, &consumer_hooks, 0};

static void fill_slot(unsigned int slot, uint16_t first)
{
    unsigned int phase, i;

    for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase)
        for (i = 0; i < LUMI_SENSOR_SAMPLES; ++i)
            scan.ring[slot].sample[phase][i] = (uint16_t)(phase == 1 ? 0 : first + 7 * i + phase);
}

static void expect_decoded(unsigned int slot)
{
    static const float zero[3] = {0.0f, 0.0f, 0.0f};
    lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];

    assert(lumi_sensor_decode(&scan.ring[slot], zero, pairs));
    assert(memcmp(consumer.decoded, pairs, sizeof pairs) == 0);
}

/* T18: a consumer index outside the ring, which the ring's own updates never make, is put
 * back into the ring and that call decodes nothing more; the next call goes on from there.
 * Stock decodes from outside the ring (the replica: LUMI_KEYS_UNSUPPORTED). */
static void test_t18_index_outside_the_ring(void)
{
    static const uint32_t stray[] = {4, 5, 6, 7, 0x120, 0x07FFFFFFu, 0x08000002u, 0x80000001u, 0xFFFFFFFEu};
    lumi_sensor_pair kept[LUMI_SENSOR_KEYS];
    unsigned int i;

    assert(LUMI_FIX_T18);
    for (i = 0; i < sizeof stray / sizeof stray[0]; ++i) {
        lumi_consumer_init(&consumer);
        lumi_scan_init(&scan);
        lumi_topology_init(&topology);
        lumi_config_init(&config);
        memset(&vm, 0, sizeof vm);
        store16(vm.image + ACK, 0xFFFF);
        vm.image[INITIALISE] = 1;
        memset(&in, 0, sizeof in);
        memset(&keys, 0, sizeof keys);
        consumer_env.tick = 0;
        fill_slot(0, 100);
        fill_slot(1, 400);
        fill_slot(2, 700);
        fill_slot(3, 1000);
        /* The neighbour, stock's: one frame waiting in slot 0. */
        scan.producer = 2;
        frames_seen = 0;
        assert(lumi_consumer_task(&consumer, &consumer_env) == LUMI_KEYS_OK);
        assert(frames_seen == 1 && scan.consumer == 1 && consumer.frames == 1);
        expect_decoded(0);
        memcpy(kept, consumer.decoded, sizeof kept);
        /* The stray index: back in the ring, no frame, the rest of the task as ever. */
        scan.consumer = stray[i];
        scan.producer = stray[i] == 6 ? 0 : 3; /* 6 and 3 are stock's count of 0: no frame is tried */
        frames_seen = 0;
        assert(lumi_consumer_task(&consumer, &consumer_env) == LUMI_KEYS_OK);
        assert(frames_seen == 0 && scan.consumer == (stray[i] & 3) && consumer.frames == 2);
        assert(memcmp(consumer.decoded, kept, sizeof kept) == 0);
        /* The next call is the ring's own. */
        scan.consumer = 1;
        scan.producer = 3;
        assert(lumi_consumer_task(&consumer, &consumer_env) == LUMI_KEYS_OK);
        assert(frames_seen == 1 && scan.consumer == 2 && consumer.frames == 3);
        expect_decoded(1);
    }
}

#define LEDS_BASE LUMI_LEDS_ADDRESS
#define SR1 0x40005414u

/* A bus whose I2C always answers at once: SR1 shows SB, ADDR and TxE. */
static uint32_t leds_read(void *context, uint32_t address)
{
    (void)context;
    return address == SR1 ? 0x83u : 0;
}

static void leds_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static void leds_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static const lumi_leds_bus leds_bus = {NULL, leds_read, leds_write, leds_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env leds_env = {LEDS_BASE, frame, &leds_bus};
static lumi_leds leds;
static uint8_t light_buffer[512];
static lumi_queue light_nordic;
static uint8_t key_note[LUMI_LIGHTING_KEYS], repaint;
static uint32_t notes[4], activity;
static float brightness;
static lumi_lighting lighting;
static lumi_lighting_env light_env;

/* The frame of the scale mode with config 22 at this value. */
static void scale_frame(int32_t scale, uint32_t out[LUMI_LEDS_FRAME])
{
    int32_t index;
    unsigned int i;

    lumi_leds_init(&leds);
    leds.block[LUMI_LEDS_CONFIGURATION] = 0;
    store32(leds.block + LUMI_LEDS_DRIVERS, LEDS_BASE + 0x004);
    store32(leds.block + LUMI_LEDS_DRIVERS + 4, LEDS_BASE + 0x02C);
    store32(leds.block + LUMI_LEDS_DRIVERS + 8, LEDS_BASE + 0x054);
    memset(frame, 0, sizeof frame);
    lumi_config_init(&config);
    memset(&keys, 0, sizeof keys);
    lumi_queue_init(&light_nordic, light_buffer, sizeof light_buffer);
    memset(key_note, 0xFF, sizeof key_note);
    memset(notes, 0, sizeof notes);
    repaint = 1;
    activity = 0;
    brightness = 1.0f;
    lumi_lighting_init(&lighting);
    memset(&light_env, 0, sizeof light_env);
    light_env.leds = &leds;
    light_env.leds_env = &leds_env;
    light_env.config = &config.table;
    light_env.keys = &keys;
    light_env.nordic = &light_nordic;
    light_env.key_note = key_note;
    light_env.notes = notes;
    light_env.repaint = &repaint;
    light_env.brightness = &brightness;
    light_env.activity = &activity;
    light_env.scale_leds = 1;
    light_env.program = 1;
    light_env.tick = 5000;
    lumi_config_table_set(&config.table, 100, 1);
    assert(lumi_config_table_find(&config.table, 0x16, &index));
    config.table.entries[index].value = scale;
    for (i = 0; i < 7; ++i)
        assert(lumi_lighting_task(&lighting, &light_env) == LUMI_KEYS_OK);
    memcpy(out, frame, sizeof frame);
}

/* LED_L10: a scale past the 19 masks lights as the last one, the chromatic scale, as the
 * chord router plays it (C5). Stock takes the flash after the table as the mask. */
static void test_led_l10_scale_past_the_masks(void)
{
    static const int32_t past[] = {19, 20, 26, 27, 127, 255};
    uint32_t chromatic[LUMI_LEDS_FRAME], major[LUMI_LEDS_FRAME], got[LUMI_LEDS_FRAME];
    uint32_t root, note;
    unsigned int i;

    assert(LUMI_FIX_LED_L10);
    /* The neighbours, stock's: the major scale and the chromatic. */
    scale_frame(0, major);
    root = (uint32_t)lumi_config_table_value(&config.table, 35);
    note = (uint32_t)lumi_config_table_value(&config.table, 34);
    assert(major[0] == root && major[1] == 0 && major[2] == note && major[3] == 0 && major[4] == note);
    scale_frame(18, chromatic);
    assert(chromatic[0] == root && chromatic[12] == root);
    for (i = 1; i < 12; ++i)
        assert(chromatic[i] == note);
    /* Scale 19's stock mask is 0: every key dark. */
    assert(lumi_lighting_masks[19] == 0);
    for (i = 0; i < sizeof past / sizeof past[0]; ++i) {
        scale_frame(past[i], got);
        assert(memcmp(got, chromatic, sizeof got) == 0);
    }
}

int main(void)
{
    test_u9_wlength_unsigned();
    test_u19_endpoints_past_the_tables();
    test_b16_table_full();
    test_t18_index_outside_the_ring();
    test_led_l10_scale_past_the_masks();
    puts("fix_usb: U9 U19 B16 T18 LED_L10 pass");
    return 0;
}
