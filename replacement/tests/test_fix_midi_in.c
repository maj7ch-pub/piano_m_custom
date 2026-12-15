/* The fixes of stock's bugs in MIDI input, the topology, the Nordic link, the buttons, the
 * clock and the settings (docs/fixes/midi-in.md), built with the fixes on: for each, the
 * faulty input's new result and a well-formed neighbour that keeps stock's.
 */
#include "lumi_buttons.h"
#include "lumi_clock.h"
#include "lumi_config.h"
#include "lumi_midi_in.h"
#include "lumi_nordic.h"
#include "lumi_topology.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static uint32_t word32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void set32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

/* ---- MIDI input ---- */

#define OTG 0x40040000u

static uint8_t usb_storage[1024], nordic_storage[1024], usb_in_storage[4096], nordic_in_storage[4096];
static lumi_queue usb_out, nordic_out, usb_in, nordic_in;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_midi_out_config route;
static lumi_topology topology, before;
static lumi_clock beat_clock;
static lumi_config_table table;
static lumi_midi_in in;

/* The bus: the OTP word and FLASH with its unlock keys; all else reads 0. */
static uint32_t otp, flash_cr;
static unsigned int keys;

static uint32_t bus_read(void *context, uint32_t address, unsigned int size)
{
    (void)context;
    (void)size;
    return address == LUMI_MIDI_IN_OTP ? otp : address == LUMI_MIDI_IN_FLASH_CR ? flash_cr : 0;
}

static void bus_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    if (address == LUMI_MIDI_IN_FLASH_KEYR) {
        if (keys == 1 && value == 0xCDEF89ABu)
            flash_cr &= ~0x80000000u;
        keys = value == 0x45670123u;
    } else if (address == LUMI_MIDI_IN_FLASH_CR) {
        flash_cr = value;
    } else if (address == LUMI_MIDI_IN_OTP) {
        assert(flash_cr == 0x201);
        otp = value;
    }
}

typedef struct {
    uint32_t id, a, b, c;
} event;

static event events[64];
static unsigned int event_count, packets, saves;

static void push_event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    assert(event_count < 64);
    events[event_count].id = id;
    events[event_count].a = a;
    events[event_count].b = b;
    events[event_count].c = c;
    ++event_count;
}

static void packet(void *context, const uint8_t *message, uint16_t length)
{
    (void)context;
    (void)message;
    (void)length;
    ++packets;
}

static void button(void *context, uint32_t which, uint32_t down)
{
    (void)context;
    (void)which;
    (void)down;
}

static void save(void *context)
{
    (void)context;
    ++saves;
}

static const lumi_midi_in_bus bus = {NULL, bus_read, bus_write};
static const lumi_midi_in_hooks hooks = {{NULL, push_event}, NULL, packet, button, save};
static lumi_midi_in_env env;

/* USB-active as given; master: one record with the master flag. */
static void setup(uint8_t usb_active, uint8_t master)
{
    lumi_queue_init(&usb_out, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic_out, nordic_storage, sizeof nordic_storage);
    lumi_queue_init(&usb_in, usb_in_storage, sizeof usb_in_storage);
    lumi_queue_init(&nordic_in, nordic_in_storage, sizeof nordic_in_storage);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, &usb_out, &nordic_out, &chord);
    lumi_midi_out_config_defaults(&route);
    route.usb_active = usb_active;
    lumi_topology_init(&topology);
    if (master) {
        topology.image[LUMI_TOPOLOGY_COUNT] = 1;
        lumi_topology_record(&topology, 0)[LUMI_TOPOLOGY_MASTER] = 1;
    }
    lumi_clock_init(&beat_clock);
    lumi_config_table_reset(&table);
    lumi_midi_in_init(&in);
    keys = 0;
    otp = 0xFFFFFFFFu;
    flash_cr = 0x80000000u;
    event_count = packets = saves = 0;
    env.out = &out;
    env.route = &route;
    env.topology = &topology;
    env.clock = &beat_clock;
    env.table = &table;
    env.bus = &bus;
    env.hooks = &hooks;
    env.tick = 1234;
}

static void feed(lumi_queue *queue, uint8_t code, uint8_t b1, uint8_t b2, uint8_t b3)
{
    uint8_t bytes[4];

    bytes[0] = code;
    bytes[1] = b1;
    bytes[2] = b2;
    bytes[3] = b3;
    lumi_queue_append(queue, bytes, 4);
}

static int nordic(void)
{
    return lumi_midi_in_nordic(&in, &nordic_in, &env);
}

static int usb(void)
{
    return lumi_midi_in_usb(&in, &usb_in, &env);
}

static int routed(uint32_t source, const void *message, uint16_t length)
{
    uint8_t copy[64];

    assert(length <= sizeof copy);
    memcpy(copy, message, length);
    return lumi_midi_in_route(&in, source, copy, length, &env);
}

/* I8: the lock is written with PG cleared. */
static void test_flash_lock(void)
{
    setup(0, 0);
    assert(routed(0, "\xf0\x00\x21\x10\x4a\x01\xf7", 7) == LUMI_KEYS_OK);
    assert(otp == 1 && flash_cr == 0x80000200u);
}

/* I10: the 16 settings bytes are taken only from a message that has them. */
static void test_short_settings(void)
{
    uint8_t m[24] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x30};
    uint8_t was[sizeof in.settings];
    unsigned int i;

    setup(1, 0);
    for (i = 0; i < 16; ++i)
        m[7 + i] = (uint8_t)(i + 1);
    m[23] = 0xF7;
    memcpy(was, in.settings, sizeof was);
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3d\x30\x09\xf7", 9) == LUMI_KEYS_OK);
    m[22] = 0xF7;
    assert(routed(0, m, 23) == LUMI_KEYS_OK && memcmp(was, in.settings, sizeof was) == 0);
    m[22] = 16;
    assert(routed(0, m, 24) == LUMI_KEYS_OK && in.settings[0] == 1 && in.settings[15] == 16);
    /* A message that ends before the bytes its command reads is ignored. */
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3d", 6) == LUMI_KEYS_OK);
}

/* I14: a velocity past the colour table takes its last colour. */
static void test_colour_velocity(void)
{
    uint32_t last;

    setup(1, 1);
    feed(&usb_in, 0x09, 0x90, 48, 127);
    assert(usb() == LUMI_KEYS_OK && out.key_note[0] == 48);
    last = out.key_colour[0];
    out.key_colour[0] = 0;
    feed(&usb_in, 0x09, 0x90, 48, 0xFF);
    assert(usb() == LUMI_KEYS_OK && out.key_colour[0] == last);
    /* The message itself goes on as it came. */
    assert(event_count == 2 && events[1].a == 0x9030FF);
    out.key_colour[0] = 0;
    assert(routed(1, "\xf0\x00\x21\x10\x76\x00\x10\x30\xc8\xf7", 10) == LUMI_KEYS_OK);
    assert(out.key_colour[0] == 0 || out.key_colour[0] == last);
}

/* I15: the resync reads the last bytes away and leaves the write offset. */
static void test_resync(void)
{
    setup(0, 0);
    lumi_queue_append(&nordic_in, (const uint8_t *)"\x20\x01\x02\x03\x04", 5);
    assert(nordic() == LUMI_KEYS_OK);
    assert(nordic_in.write == 5 && nordic_in.read == 5 && event_count == 0);
    feed(&nordic_in, 0x09, 0x90, 60, 100);
    assert(nordic() == LUMI_KEYS_OK && event_count == 1 && events[0].a == 0x903C64);
}

/* I16: no SysEx byte past the parser's buffer; an overlong one is dropped whole. */
static void overlong(lumi_queue *queue, lumi_midi_in_parser *p, int (*run)(void))
{
    unsigned int i, sent;

    /* Stock's overflow: a start extending an open single-byte SysEx to the end. */
    feed(queue, 0x0F, 0xF0, 0, 0);
    for (i = 1; i < LUMI_MIDI_IN_BUFFER - 3; ++i)
        feed(queue, 0x0F, 0x01, 0, 0);
    assert(run() == LUMI_KEYS_OK && p->length == LUMI_MIDI_IN_BUFFER - 3);
    feed(queue, 0x04, 0xF0, 0x00, 0x21);
    assert(run() == LUMI_KEYS_OK && p->length == 3 && p->sysex == 1);
    feed(queue, 0x04, 0x10, 0x75, 0x31);
    feed(queue, 0x06, 0x05, 0xF7, 0x00);
    assert(run() == LUMI_KEYS_OK && (p == &in.usb || in.device == 5) && p->length == 0);

    /* Single bytes to the end, and on. */
    feed(queue, 0x0F, 0xF0, 0, 0);
    for (i = 1; i < LUMI_MIDI_IN_BUFFER + 40; ++i) {
        feed(queue, 0x0F, 0x01, 0, 0);
        assert(run() == LUMI_KEYS_OK && p->length < LUMI_MIDI_IN_BUFFER);
    }
    assert(p->length == 0 && p->state == 0);
    feed(queue, 0x0F, 0xF7, 0, 0);
    assert(run() == LUMI_KEYS_OK && packets == 0 && saves == 0);
    sent = lumi_queue_used(&nordic_out);

    /* Three at a time. */
    feed(queue, 0x04, 0xF0, 0x00, 0x21);
    for (i = 0; i < LUMI_MIDI_IN_BUFFER / 3 + 20; ++i) {
        feed(queue, 0x04, 0x01, 0x02, 0x03);
        assert(run() == LUMI_KEYS_OK && p->length < LUMI_MIDI_IN_BUFFER);
    }
    assert(p->length == 0 && p->sysex == 0);
    feed(queue, 0x07, 0x01, 0x02, 0xF7);
    feed(queue, 0x06, 0x01, 0xF7, 0);
    feed(queue, 0x05, 0xF7, 0, 0);
    assert(run() == LUMI_KEYS_OK && p->length == 0 && packets == 0 && saves == 0 && lumi_queue_used(&nordic_out) == sent);

    /* The next SysEx is whole again. */
    feed(queue, 0x04, 0xF0, 0x00, 0x21);
    feed(queue, 0x04, 0x10, 0x75, 0x31);
    feed(queue, 0x06, 0x07, 0xF7, 0x00);
    assert(run() == LUMI_KEYS_OK && (p == &in.usb || in.device == 7) && p->length == 0);
    assert(p == &in.nordic || lumi_queue_used(&nordic_out) == sent + 12);
}

static void test_overlong(void)
{
    uint8_t after[sizeof in.buffer - LUMI_MIDI_IN_BUFFER];

    setup(0, 1);
    memset(in.buffer + LUMI_MIDI_IN_BUFFER, 0x5A, sizeof after);
    memcpy(after, in.buffer + LUMI_MIDI_IN_BUFFER, sizeof after);
    overlong(&usb_in, &in.usb, usb);
    assert(memcmp(after, in.buffer + LUMI_MIDI_IN_BUFFER, sizeof after) == 0);
    setup(0, 0);
    overlong(&nordic_in, &in.nordic, nordic);

    /* A SysEx of exactly the buffer's size is dispatched. */
    setup(0, 0);
    {
        unsigned int i;

        feed(&nordic_in, 0x04, 0xF0, 0x7D, 0x01);
        for (i = 3; i < LUMI_MIDI_IN_BUFFER - 3; i += 3)
            feed(&nordic_in, 0x04, 0x01, 0x02, 0x03);
        assert(nordic() == LUMI_KEYS_OK && in.nordic.length == LUMI_MIDI_IN_BUFFER - 3);
        feed(&nordic_in, 0x07, 0x01, 0x02, 0xF7);
        assert(nordic() == LUMI_KEYS_OK && in.nordic.length == 0 && in.nordic.sysex == 0);
    }
}

/* ---- the topology ---- */

static uint32_t put_uid(uint8_t *m, uint32_t o, uint32_t uid)
{
    m[o] = (uint8_t)(uid >> 21 & 0x7F);
    m[o + 1] = (uint8_t)(uid >> 14 & 0x7F);
    m[o + 2] = (uint8_t)(uid >> 7 & 0x7F);
    m[o + 3] = (uint8_t)(uid & 0x7F);
    return o + 4;
}

/* One block at o, with ports ports that all name far. Returns the offset after it. */
static uint32_t put_record(uint8_t *m, uint32_t o, uint32_t uid, uint8_t index, uint8_t ports, uint32_t far)
{
    uint32_t i;

    o = put_uid(m, o, uid);
    m[o++] = index;
    m[o++] = 0x21;
    m[o++] = 0;
    m[o++] = 0x10;
    m[o++] = 1;
    m[o++] = 3;
    m[o++] = 1;
    for (i = 0; i < 16; ++i)
        m[o++] = (uint8_t)"LKB0000000000001"[i];
    m[o++] = 1;
    m[o++] = 'A';
    m[o++] = 5;
    for (i = 0; i < 5; ++i)
        m[o++] = (uint8_t)"1.3.9"[i];
    m[o++] = ports;
    for (i = 0; i < ports; ++i) {
        m[o++] = (uint8_t)i;
        o = put_uid(m, o, far);
    }
    return o;
}

/* The header, and the checksum and F7 after the records ending at o. */
static uint16_t finish(uint8_t *m, uint32_t o, uint8_t first, uint8_t total, uint8_t here)
{
    static const uint8_t header[] = {0xF0, 0x00, 0x21, 0x10, 0x75, 0x30};
    uint8_t check = (uint8_t)o;
    uint32_t i;

    memcpy(m, header, sizeof header);
    m[6] = first;
    m[7] = total;
    m[8] = here;
    m[9] = 0x42;
    m[10] = 0x3E;
    for (i = 0; i < o; ++i)
        check = (uint8_t)((check << 1 | check >> 7) ^ m[i]);
    m[o] = check & 0x7F;
    m[o + 1] = 0xF7;
    return (uint16_t)(o + 2);
}

/* The message is ignored whole. */
static void ignored(const uint8_t *m, uint16_t length, uint32_t readable)
{
    int changed = 1;

    memcpy(&before, &topology, sizeof topology);
    assert(lumi_topology_message(&topology, m, length, readable, &changed) == LUMI_KEYS_OK);
    assert(!changed && memcmp(&before, &topology, sizeof topology) == 0);
}

/* I17: the parse stays inside the message, and a message with fewer records than it
 * claims, or with a record past the last slot, is ignored.
 */
static void test_topology_message(void)
{
    static uint8_t m[8192];
    uint32_t o, one;
    uint16_t length;
    int changed;

    /* A second record reaching past the length, in bytes still readable. */
    lumi_topology_init(&topology);
    one = put_record(m, 11, 0x1234, 0, 1, 0x5678);
    put_record(m, one, 0x5678, 1, 1, 0x1234);
    length = finish(m, one + 10, 0, 2, 2);
    ignored(m, length, sizeof m);
    /* Two claimed, one there. */
    length = finish(m, one, 0, 2, 2);
    ignored(m, length, length);
    /* A record for slot 63. */
    topology.image[LUMI_TOPOLOGY_NEXT] = 62;
    o = put_record(m, 11, 0x1234, 0, 0, 0);
    o = put_record(m, o, 0x5678, 1, 0, 0);
    length = finish(m, o, 62, 100, 2);
    ignored(m, length, length);
    /* The well-formed pair is taken. */
    o = put_record(m, 11, 0x1234, 0, 1, 0x5678);
    o = put_record(m, o, 0x5678, 1, 1, 0x1234);
    length = finish(m, o, 0, 2, 2);
    assert(lumi_topology_message(&topology, m, length, length, &changed) == LUMI_KEYS_OK && changed);
    assert(lumi_topology_count(&topology) == 2 && topology.image[LUMI_TOPOLOGY_NEXT] == 2);
    assert(topology.image[LUMI_TOPOLOGY_LINK_COUNT] == 1);
}

/* I18: a topology of more than 63 records is ignored; the links stop at the 252 the
 * list holds.
 */
static void test_topology_bounds(void)
{
    static uint8_t m[8192];
    uint32_t o, i;
    uint16_t length;
    int changed;

    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_NEXT] = 60;
    o = 11;
    for (i = 0; i < 3; ++i)
        o = put_record(m, o, 0x100 + i, (uint8_t)i, 0, 0);
    length = finish(m, o, 60, 64, 3);
    ignored(m, length, length);

    /* 63 records in pairs, each naming the other on all 16 ports. */
    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_ACTIVE] = 0;
    o = 11;
    for (i = 0; i < LUMI_TOPOLOGY_RECORDS; ++i)
        o = put_record(m, o, 0x100 + i, (uint8_t)i, 16, 0x100 + (i ^ 1));
    length = finish(m, o, 0, LUMI_TOPOLOGY_RECORDS, LUMI_TOPOLOGY_RECORDS);
    memcpy(&before, &topology, sizeof topology);
    assert(lumi_topology_message(&topology, m, length, length, &changed) == LUMI_KEYS_OK && changed);
    assert(lumi_topology_count(&topology) == LUMI_TOPOLOGY_RECORDS);
    assert(word32(topology.image + LUMI_TOPOLOGY_LINK_COUNT) == 252);
    assert(topology.image[LUMI_TOPOLOGY_ACTIVE] == 0);

    /* A stale link count past the list: the list is cleared, no further. */
    topology.image[LUMI_TOPOLOGY_LINK_COUNT] = 0xFF;
    topology.image[LUMI_TOPOLOGY_LINK_COUNT + 1] = 0xFF;
    o = put_record(m, 11, 0x1234, 0, 1, 0x5678);
    o = put_record(m, o, 0x5678, 1, 1, 0x1234);
    length = finish(m, o, 0, 2, 2);
    assert(lumi_topology_message(&topology, m, length, length, &changed) == LUMI_KEYS_OK && changed);
    assert(word32(topology.image + LUMI_TOPOLOGY_LINK_COUNT) == 1 && lumi_topology_count(&topology) == 2);
    assert(word32(topology.image + LUMI_TOPOLOGY_LINKS + 12) == 0);
    assert(word32(topology.image + LUMI_TOPOLOGY_OFFSET_X) == 2);
}

static uint8_t *block(unsigned int i, uint32_t uid, uint8_t index, uint8_t ports)
{
    uint8_t *record = lumi_topology_record(&topology, i);

    memcpy(record, "LKB0000000000001", 16);
    set32(record + LUMI_TOPOLOGY_UID, uid);
    record[LUMI_TOPOLOGY_INDEX] = index;
    record[LUMI_TOPOLOGY_PORT_COUNT] = ports;
    return record;
}

static void link_port(uint8_t *record, unsigned int port, uint32_t uid)
{
    set32(record + LUMI_TOPOLOGY_PORT + 4 * port, uid);
}

/* Four Lightpads in a square, from record first and uid: P Q over R S, S first. */
static void square(unsigned int first, uint32_t uid, uint8_t ports)
{
    uint8_t *s = block(first, uid + 4, (uint8_t)(first + 3), ports), *p = block(first + 1, uid + 1, (uint8_t)first, ports);
    uint8_t *q = block(first + 2, uid + 2, (uint8_t)(first + 1), ports);
    uint8_t *r = block(first + 3, uid + 3, (uint8_t)(first + 2), ports);
    unsigned int i;

    for (i = 0; i < 4; ++i)
        memcpy(lumi_topology_record(&topology, first + i), "LPB", 3);
    link_port(p, 2, uid + 2);
    link_port(p, 0, uid + 3);
    link_port(q, 7, uid + 1);
    link_port(q, 0, uid + 4);
    link_port(r, 2, uid + 4);
    link_port(r, 5, uid + 1);
    link_port(s, 7, uid + 3);
    link_port(s, 5, uid + 2);
}

/* I22: 0x80 ports or more count as the most: its square is the first seed's (stock
 * passes the record over for any later one, and numbers the other square first).
 */
static void test_port_count(void)
{
    unsigned int i;

    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 8;
    square(0, 0x10, 1);
    square(4, 0x20, 2);
    lumi_topology_record(&topology, 0)[LUMI_TOPOLOGY_PORT_COUNT] = 0x80;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    for (i = 0; i < 8; ++i)
        assert(word32(topology.image + LUMI_TOPOLOGY_CLUSTER + 4 * i) == (i < 4 ? 1u : 2u));
}

/* I31: an index byte past the 64 cluster words gets no number, and nothing is stored. */
static void test_cluster_index(void)
{
    uint32_t far = LUMI_TOPOLOGY_CLUSTER + 4 * 200;

    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 2;
    link_port(block(0, 1, 200, 1), 7, 2);
    link_port(block(1, 2, 1, 1), 0, 1);
    memcpy(&before, &topology, sizeof topology);
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    assert(word32(topology.image + far) == word32(before.image + far));
    assert(memcmp(topology.image + LUMI_TOPOLOGY_RECORD, before.image + LUMI_TOPOLOGY_RECORD,
                  2 * LUMI_TOPOLOGY_RECORD_SIZE) == 0);
    /* Its neighbour in the row is numbered. */
    assert(word32(topology.image + LUMI_TOPOLOGY_CLUSTER + 4) == 1);
}

/* ---- the Nordic link ---- */

#define GPIOB_IDR 0x40020410u

static uint32_t addresses[64], values[64];
static unsigned int registers;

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

/* Memory, but the select pin reads high. */
static uint32_t link_read(void *context, uint32_t address)
{
    (void)context;
    return address == GPIOB_IDR ? 0x1000u : *reg(address);
}

static void link_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    *reg(address) = value;
}

static void link_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static const lumi_nordic_bus link_bus = {NULL, link_read, link_write, link_write_byte};
static const lumi_nordic_env link_env = {LUMI_NORDIC_ADDRESS, &link_bus};
static lumi_nordic link;

/* A transfer of length bytes arrives, and the link is re-armed. */
static void transfer(const void *bytes, unsigned int length)
{
    memcpy(link.block + LUMI_NORDIC_RX_BUFFER, bytes, length);
    assert(lumi_nordic_dma(&link, &link_env) == LUMI_KEYS_OK);
}

/* N14: a short transfer without the filler ends at its own last byte.
 * N15: a transfer the ring has no room for is dropped.
 */
static void test_link_input(void)
{
    static uint8_t fill[1100];
    uint8_t got[16];
    unsigned int i;

    registers = 0;
    lumi_nordic_init(&link);
    assert(lumi_nordic_start(&link, &link_env) == LUMI_KEYS_OK);
    transfer("\x01\x02\x03\x04\x05\x06\x07\x08", 8);
    assert(lumi_queue_used(&link.rings[1]) == 8);
    for (i = 0; i < LUMI_NORDIC_TRANSFER; ++i)
        assert(link.block[LUMI_NORDIC_RX_BUFFER + i] == 0xFF);
    transfer("\x11\x12\x13\x14", 4);
    assert(lumi_queue_used(&link.rings[1]) == 12);
    lumi_queue_read(&link.rings[1], got, 12);
    assert(memcmp(got, "\x01\x02\x03\x04\x05\x06\x07\x08\x11\x12\x13\x14", 12) == 0);
    /* Nothing arrived: nothing is taken twice. */
    assert(lumi_nordic_dma(&link, &link_env) == LUMI_KEYS_OK && lumi_queue_used(&link.rings[1]) == 0);

    /* 1,019 bytes waiting in the ring of 1,024: four more fit, eight do not. */
    lumi_queue_append(&link.rings[1], fill, 1019);
    transfer("\x21\x22\x23\x24\x25\x26\x27\x28", 8);
    assert(lumi_queue_used(&link.rings[1]) == 1019);
    transfer("\x31\x32\x33\x34", 4);
    assert(lumi_queue_used(&link.rings[1]) == 1023);
    lumi_queue_read(&link.rings[1], fill, 1019);
    lumi_queue_read(&link.rings[1], got, 4);
    assert(memcmp(got, "\x31\x32\x33\x34", 4) == 0);
}

/* ---- the buttons ---- */

static unsigned int button_calls;

static int button_event(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    (void)id;
    (void)a;
    (void)b;
    (void)c;
    ++button_calls;
    return LUMI_KEYS_OK;
}

static int button_other(void *context)
{
    (void)context;
    ++button_calls;
    return LUMI_KEYS_OK;
}

/* N10: an edge of a button past the third is ignored. */
static void test_button_number(void)
{
    static const lumi_buttons_hooks button_hooks = {NULL, button_event, button_other, button_other};
    static uint8_t down[LUMI_BUTTONS + 2], changed[LUMI_BUTTONS + 2];
    static uint32_t activity;
    lumi_buttons_env button_env = {down, changed, &activity, 1000, &button_hooks};
    lumi_buttons buttons;
    unsigned int i;

    lumi_buttons_init(&buttons);
    assert(lumi_buttons_edge(&buttons, &button_env, 3, 1) == LUMI_KEYS_OK);
    assert(lumi_buttons_edge(&buttons, &button_env, 0xFFFFFFFFu, 1) == LUMI_KEYS_OK);
    for (i = 0; i < sizeof down; ++i)
        assert(down[i] == 0 && changed[i] == 0);
    assert(activity == 0 && button_calls == 0);
    assert(lumi_buttons_edge(&buttons, &button_env, 2, 1) == LUMI_KEYS_OK);
    assert(down[2] == 1 && changed[2] == 1 && activity == 1000);
}

/* ---- the clock ---- */

static const lumi_event_queue clock_events = {NULL, push_event};

/* The internal pulses of ms milliseconds at tempo, and the shortest and longest time
 * between two, in ticks.
 */
static unsigned int pulses(int32_t tempo, unsigned int ms, unsigned int *shortest, unsigned int *longest)
{
    lumi_clock clock;
    unsigned int i, j, n = 0, since = 0;

    lumi_config_table_reset(&table);
    lumi_config_table_set(&table, 26, tempo);
    assert(lumi_config_table_value(&table, 26) == tempo);
    lumi_clock_init(&clock);
    *shortest = ~0u;
    *longest = 0;
    for (i = 0; i < ms; ++i) {
        if (i % 10 == 0)
            lumi_clock_tempo(&clock, &table);
        for (j = 0; j < 10; ++j)
            lumi_clock_tick(&clock);
        since += 10;
        event_count = 0;
        lumi_clock_ms(&clock, &clock_events);
        if (clock.ticks == 0) {
            if (n != 0 && since < *shortest)
                *shortest = since;
            if (n != 0 && since > *longest)
                *longest = since;
            since = 0;
            ++n;
        }
    }
    return n;
}

/* K1: the pulses average the tempo set. */
static void test_tempo(void)
{
    unsigned int n, shortest, longest;

    /* 120 bpm: 48 pulses a second, of 20 and 21 ms (stock: all 21 ms, 119.05 bpm). */
    n = pulses(120, 60000, &shortest, &longest);
    assert(n == 2880 && shortest == 200 && longest == 210);
    /* 100 bpm is 25 ms a pulse, as it was. */
    n = pulses(100, 60000, &shortest, &longest);
    assert(n == 2400 && shortest == 250 && longest == 250);
    n = pulses(137, 60000, &shortest, &longest);
    assert(n == 3288 && shortest == 180 && longest == 190);
    n = pulses(500, 60000, &shortest, &longest);
    assert(n == 12000 && shortest == 50 && longest == 50);
    n = pulses(1, 600000, &shortest, &longest);
    assert(n == 240 && shortest == 25000 && longest == 25000);
}

/* K2: the song position counts sixteenths. */
static void test_song_position(void)
{
    lumi_clock clock;

    lumi_clock_init(&clock);
    event_count = 0;
    /* Position 10: beat 2 of bar 0, at its third 16th. */
    assert(lumi_clock_message(&clock, 0xF2, 10, 0, &clock_events));
    assert(event_count == 1 && events[0].id == LUMI_CLOCK_EVENT_SIXTEENTH && events[0].a == 10);
    assert(clock.beats == 2 && clock.beat == 2 && clock.sixteenth == 3 && clock.pulse == 0);
    event_count = 0;
    assert(lumi_clock_message(&clock, 0xF2, 0x7F, 0x01, &clock_events)); /* 255 */
    assert(event_count == 3 && events[0].a == 15 && events[1].id == LUMI_CLOCK_EVENT_BEAT && events[1].a == 3);
    assert(events[2].id == LUMI_CLOCK_EVENT_BAR && events[2].a == 16);
    assert(clock.beats == 64 && clock.beat == 0 && clock.sixteenth == 0);
}

/* K7: the external tempo is stored to the nearest. */
static void test_external_tempo(void)
{
    lumi_clock clock;

    lumi_config_table_reset(&table);
    lumi_clock_init(&clock);
    clock.external = 1;
    clock.tempo8 = 924; /* 115.5 */
    lumi_clock_tempo(&clock, &table);
    assert(lumi_config_table_value(&table, 26) == 116);
    clock.tempo8 = 923;
    lumi_clock_tempo(&clock, &table);
    assert(lumi_config_table_value(&table, 26) == 115);
    clock.tempo8 = 960;
    lumi_clock_tempo(&clock, &table);
    assert(lumi_config_table_value(&table, 26) == 120);
}

/* ---- the settings ---- */

static lumi_config config;
static lumi_config_env config_env;

static void config_setup(void)
{
    lumi_queue_init(&usb_out, usb_storage, sizeof usb_storage);
    lumi_queue_init(&nordic_out, nordic_storage, sizeof nordic_storage);
    lumi_chord_init(&chord);
    lumi_midi_out_init(&out, &usb_out, &nordic_out, &chord);
    lumi_midi_out_config_defaults(&route);
    lumi_config_init(&config);
    memset(&config_env, 0, sizeof config_env);
    config_env.out = &out;
    config_env.route = &route;
}

/* The SysEx bytes queued, from their USB-MIDI events. */
static uint32_t drain(lumi_queue *queue, uint8_t *data)
{
    static const uint8_t sizes[16] = {[4] = 3, [5] = 1, [6] = 2, [7] = 3};
    uint32_t length = 0;
    uint8_t bytes[4];

    while (lumi_queue_used(queue) >= 4) {
        lumi_queue_read(queue, bytes, 4);
        memcpy(data + length, bytes + 1, sizes[bytes[0] & 0x0F]);
        length += sizes[bytes[0] & 0x0F];
    }
    return length;
}

static void announced(uint8_t mode, uint8_t base, uint8_t count)
{
    const uint8_t want[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x0D, mode, base, count, 0xF7};
    uint8_t data[512];

    assert(drain(&nordic_out, data) == sizeof want && memcmp(data, want, sizeof want) == 0);
}

/* P3: the announcement's three bytes are data bytes. */
static void test_announce(void)
{
    lumi_config_table *t = &config.table;

    config_setup();
    lumi_config_table_set(t, 2, 0);
    lumi_config_table_set(t, 0, 3);
    lumi_config_table_set(t, 1, 10);
    assert(lumi_config_announce(&config, &config_env) == LUMI_KEYS_OK);
    announced(0, 2, 8);
    lumi_config_table_set(t, 0, 10);
    lumi_config_table_set(t, 1, 3);
    lumi_config_announce(&config, &config_env);
    announced(0, 9, 250 & 0x7F);
    lumi_config_table_range(t, 0, 0, 255);
    lumi_config_table_set(t, 0, 200);
    lumi_config_announce(&config, &config_env);
    announced(0, 199 & 0x7F, 60);
}

/* P6: the broadcast goes to the 64 blocks the id array has. */
static void test_broadcast(void)
{
    static const uint32_t record_ids[] = {111, 222};
    static const uint8_t record_devices[] = {0, 2};
    static uint32_t block_ids[LUMI_CONFIG_BLOCK_IDS];
    lumi_config_topology blocks;
    uint8_t data[512];
    unsigned int i;

    for (i = 0; i < LUMI_CONFIG_BLOCK_IDS; ++i)
        block_ids[i] = i < 64 ? 111 : 222;
    blocks.blocks = 258;
    blocks.block_ids = block_ids;
    blocks.records = 2;
    blocks.record_ids = record_ids;
    blocks.record_devices = record_devices;
    config_setup();
    config_env.topology = &blocks;
    lumi_config_table_flags(&config.table, 3, 1, 0);
    assert(lumi_config_broadcast(&config, &config_env, 3) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&nordic_out) == 0);
    block_ids[63] = 222;
    blocks.blocks = 64;
    assert(lumi_config_broadcast(&config, &config_env, 3) == LUMI_KEYS_OK);
    assert(drain(&nordic_out, data) == 16 && data[5] == 2);
}

/* P7: a memo index outside the table is not used. */
static void test_memo(void)
{
    lumi_config_table *t = &config.table;
    int32_t index;

    config_setup();
    lumi_config_table_set(t, 3, 50);
    t->memo_id = 3;
    t->memo_index = LUMI_CONFIG_ENTRIES;
    assert(lumi_config_table_value(t, 3) == 50 && t->memo_index < LUMI_CONFIG_ENTRIES);
    t->memo_index = -1;
    assert(lumi_config_table_find(t, 3, &index) && index >= 0 && index < LUMI_CONFIG_ENTRIES);
    assert(t->memo_index == index && t->entries[index].id == 3);
}

int main(void)
{
    test_flash_lock();
    test_short_settings();
    test_colour_velocity();
    test_resync();
    test_overlong();
    test_topology_message();
    test_topology_bounds();
    test_port_count();
    test_cluster_index();
    test_link_input();
    test_button_number();
    test_tempo();
    test_song_position();
    test_external_tempo();
    test_announce();
    test_broadcast();
    test_memo();
    puts("fix_midi_in: I8 I10 I14-I18 I22 I31 N10 N14 N15 K1 K2 K7 P3 P6 P7 pass");
    return 0;
}
