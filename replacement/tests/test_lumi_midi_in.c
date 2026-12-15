#include "lumi_midi_in.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define OTG 0x40040000u

static uint8_t usb_storage[1024], nordic_storage[1024], usb_in_storage[4096], nordic_in_storage[4096];
static lumi_queue usb_out, nordic_out, usb_in, nordic_in;
static lumi_chord chord;
static lumi_midi_out out;
static lumi_midi_out_config route;
static lumi_topology topology;
static lumi_clock beat_clock;
static lumi_config_table table;
static lumi_midi_in in;

/* The bus: the serial bytes, the OTP word, FLASH with its unlock keys, the
 * OTG registers, and a tick that advances on every read. Accesses are logged.
 */
typedef struct {
    uint32_t address, value;
    int write;
} access;

static access accesses[512];
static unsigned int access_count, keys;
static uint32_t otp, flash_cr, dctl, gahbcfg, tick;
static uint8_t serial[20];

static void log_access(uint32_t address, uint32_t value, int write)
{
    assert(access_count < sizeof accesses / sizeof accesses[0]);
    accesses[access_count].address = address;
    accesses[access_count].value = value;
    accesses[access_count].write = write;
    ++access_count;
}

static uint32_t bus_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value;

    (void)context;
    if (address >= LUMI_MIDI_IN_SERIAL && address < LUMI_MIDI_IN_SERIAL + 20) {
        assert(size == 1);
        value = serial[address - LUMI_MIDI_IN_SERIAL];
    } else {
        assert(size == 4);
        if (address == LUMI_MIDI_IN_OTP)
            value = otp;
        else if (address == LUMI_MIDI_IN_FLASH_CR)
            value = flash_cr;
        else if (address == LUMI_MIDI_IN_FLASH_SR)
            value = 0;
        else if (address == OTG + LUMI_MIDI_IN_OTG_DCTL)
            value = dctl;
        else if (address == OTG + LUMI_MIDI_IN_OTG_GAHBCFG)
            value = gahbcfg;
        else if (address == LUMI_MIDI_IN_TICK)
            value = tick++;
        else
            assert(0);
    }
    log_access(address, value, 0);
    return value;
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
    } else if (address == OTG + LUMI_MIDI_IN_OTG_DCTL) {
        dctl = value;
    } else if (address == OTG + LUMI_MIDI_IN_OTG_GAHBCFG) {
        gahbcfg = value;
    } else {
        assert(0);
    }
    log_access(address, value, 1);
}

static unsigned int reads_of(uint32_t address)
{
    unsigned int i, n = 0;

    for (i = 0; i < access_count; ++i)
        n += !accesses[i].write && accesses[i].address == address;
    return n;
}

/* The hooks, recorded. */
typedef struct {
    uint32_t id, a, b, c;
} event;

static event events[64];
static unsigned int event_count, packets, saves, button_count;
static uint16_t packet_length;
static uint32_t buttons[8][2];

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
    ++packets;
    packet_length = length;
}

static void button(void *context, uint32_t which, uint32_t down)
{
    (void)context;
    assert(button_count < 8);
    buttons[button_count][0] = which;
    buttons[button_count][1] = down;
    ++button_count;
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
    access_count = keys = 0;
    otp = 0xFFFFFFFFu;
    flash_cr = 0x80000000u;
    dctl = 0;
    gahbcfg = 1;
    tick = 100;
    event_count = packets = saves = button_count = 0;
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

/* Everything queued since the last check is exactly these bytes. */
static void expect(lumi_queue *queue, const void *bytes, uint32_t length)
{
    uint8_t data[256];

    assert(lumi_queue_used(queue) == length);
    lumi_queue_read(queue, data, length);
    assert(memcmp(data, bytes, length) == 0);
}

/* What the bounded setter leaves for id after value. */
static int32_t settable(uint32_t id, int32_t value)
{
    int32_t index;

    assert(lumi_config_table_find(&table, id, &index));
    if (value < table.entries[index].min || value > table.entries[index].max)
        return table.entries[index].value;
    return value;
}

static void test_boot(void)
{
    setup(0, 0);
    assert(in.usb.offset == 0 && in.usb.source == 1 && in.usb.capacity == LUMI_MIDI_IN_BUFFER);
    assert(in.nordic.offset == LUMI_MIDI_IN_BUFFER && in.nordic.source == 0);
    assert(in.rpn[15].msb == 0xFF && in.rpn[15].lsb == 0xFF && in.rpn[15].kind == 0);
    assert(in.rpn_channel == 0xFF && in.rpn_parameter == 0xFFFF && in.rpn_value == 0);
    assert(in.leds[1][23] == 0xFF000000u && in.mode == 5 && in.usb_base == OTG && in.device == 0);
    assert(lumi_midi_in_nordic(NULL, &nordic_in, &env) == LUMI_KEYS_INVALID);
    assert(lumi_midi_in_usb(&in, NULL, &env) == LUMI_KEYS_INVALID);
    env.bus = NULL;
    assert(lumi_midi_in_route(&in, 0, usb_storage, 6, &env) == LUMI_KEYS_INVALID);
}

static void test_short(void)
{
    setup(0, 0);
    feed(&nordic_in, 0x09, 0x92, 60, 100);
    feed(&nordic_in, 0x0B, 0xB2, 7, 90);
    assert(nordic() == LUMI_KEYS_OK);
    assert(event_count == 2 && events[0].id == 5 && events[0].a == 0x923C64 && events[1].a == 0xB2075A);
    assert(in.activity == 1234 && lumi_queue_used(&usb_out) == 0 && lumi_queue_used(&nordic_out) == 0);
    assert(in.nordic.running == 0xB2 && in.nordic.state == 1 && in.nordic.count == 2);
    /* Running status through single bytes. */
    env.tick = 2000;
    feed(&nordic_in, 0x0F, 0x3C, 0, 0);
    feed(&nordic_in, 0x0F, 0x40, 0, 0);
    assert(nordic() == LUMI_KEYS_OK);
    assert(event_count == 3 && events[2].a == 0xB23C40 && in.activity == 1234);
    /* Three bytes or fewer wait. */
    lumi_queue_append(&nordic_in, (const uint8_t *)"\x09\x90\x3c", 3);
    assert(nordic() == LUMI_KEYS_OK && event_count == 3 && lumi_queue_used(&nordic_in) == 3);
    lumi_queue_append(&nordic_in, (const uint8_t *)"\x64", 1);
    assert(nordic() == LUMI_KEYS_OK && event_count == 4 && events[3].a == 0x903C64 && in.activity == 2000);
}

static void test_rpn(void)
{
    setup(0, 0);
    feed(&nordic_in, 0x0B, 0xB1, 101, 0);
    feed(&nordic_in, 0x0B, 0xB1, 100, 0);
    feed(&nordic_in, 0x0B, 0xB1, 38, 5);
    feed(&nordic_in, 0x0B, 0xB1, 6, 2);
    assert(nordic() == LUMI_KEYS_OK);
    assert(event_count == 1 && events[0].id == 13 && events[0].a == 1 && events[0].b == 0 && events[0].c == 261);
    assert(in.rpn_channel == 1 && in.rpn_parameter == 0 && in.rpn_value == 261 && in.rpn[1].data_lsb == 0);
    /* Switching to NRPN clears the other byte. */
    feed(&nordic_in, 0x0B, 0xB1, 99, 1);
    feed(&nordic_in, 0x0B, 0xB1, 6, 3);
    assert(nordic() == LUMI_KEYS_OK && event_count == 1 && in.rpn[1].lsb == 0xFF);
    feed(&nordic_in, 0x0B, 0xB1, 98, 2);
    feed(&nordic_in, 0x0B, 0xB1, 6, 3);
    assert(nordic() == LUMI_KEYS_OK && event_count == 2);
    assert(events[1].id == 13 && events[1].b == 0x8082 && events[1].c == 384);
    /* Controller 38 counts only before 6. */
    feed(&nordic_in, 0x0B, 0xB1, 6, 4);
    feed(&nordic_in, 0x0B, 0xB1, 38, 9);
    assert(nordic() == LUMI_KEYS_OK && event_count == 3 && events[2].c == 512);
    feed(&nordic_in, 0x0B, 0xB1, 6, 0);
    feed(&nordic_in, 0x0B, 0xB1, 7, 100);
    assert(nordic() == LUMI_KEYS_OK && event_count == 5 && events[3].c == 9);
    assert(events[4].id == 5 && events[4].a == 0xB10764);
}

static void test_clock(void)
{
    unsigned int i;

    setup(0, 0);
    for (i = 0; i < 6; ++i)
        feed(&nordic_in, 0x0F, 0xF8, 0, 0);
    assert(nordic() == LUMI_KEYS_OK);
    assert(event_count == 1 && events[0].id == LUMI_CLOCK_EVENT_SIXTEENTH);
    feed(&nordic_in, 0x0F, 0xFA, 0, 0);
    assert(nordic() == LUMI_KEYS_OK && beat_clock.external && event_count == 1);
    feed(&nordic_in, 0x03, 0xF2, 10, 0);
    assert(nordic() == LUMI_KEYS_OK && beat_clock.beats == 11 && event_count == 3);
}

static void test_forwarding(void)
{
    /* Without a master record, USB input is dropped. */
    setup(1, 0);
    feed(&usb_in, 0x09, 0x90, 60, 100);
    assert(usb() == LUMI_KEYS_OK);
    assert(event_count == 0 && lumi_queue_used(&nordic_out) == 0 && lumi_queue_used(&usb_out) == 0);
    /* On the master it goes to the Nordic and LittleFoot. */
    setup(1, 1);
    feed(&usb_in, 0x09, 0x90, 60, 100);
    assert(usb() == LUMI_KEYS_OK);
    expect(&nordic_out, "\x09\x90\x3c\x64", 4);
    assert(event_count == 1 && events[0].a == 0x903C64 && in.activity == 1234);
    /* From the Nordic on a USB-active master: to the host, outside mode 3 no
     * further, but a note still counts as activity. */
    env.tick = 2000;
    feed(&nordic_in, 0x08, 0x80, 60, 0);
    assert(nordic() == LUMI_KEYS_OK);
    expect(&usb_out, "\x08\x80\x3c\x00", 4);
    assert(event_count == 1 && in.activity == 2000);
    in.mode = 3;
    feed(&nordic_in, 0x09, 0x91, 61, 1);
    assert(nordic() == LUMI_KEYS_OK);
    expect(&usb_out, "\x09\x91\x3d\x01", 4);
    assert(event_count == 2 && events[1].a == 0x913D01);
}

static void test_sysex(void)
{
    static const uint8_t device[] = {0xF0, 0x00, 0x21, 0x10, 0x75, 0x31, 0x07, 0xF7};
    unsigned int i;

    setup(0, 0);
    feed(&nordic_in, 0x04, 0xF0, 0x00, 0x21);
    feed(&nordic_in, 0x04, 0x10, 0x75, 0x31);
    feed(&nordic_in, 0x06, 0x05, 0xF7, 0x00);
    assert(nordic() == LUMI_KEYS_OK);
    assert(in.device == 5 && in.nordic.length == 0 && in.nordic.sysex == 0 && in.nordic.state == 0);
    for (i = 0; i < sizeof device; ++i)
        feed(&nordic_in, 0x0F, device[i], 0, 0);
    assert(nordic() == LUMI_KEYS_OK && in.device == 7 && in.nordic.length == 0);
    /* A device byte above 0x3F is ignored. */
    assert(routed(0, "\xf0\x00\x21\x10\x75\x31\x40\xf7", 8) == LUMI_KEYS_OK && in.device == 7);
    /* MMC of more than 7 bytes goes to the host packet decoder. */
    assert(routed(0, "\xf0\x7f\x7f\x06\x02\xf7\xf7", 7) == LUMI_KEYS_OK && packets == 0);
    assert(routed(0, "\xf0\x7f\x7f\x06\x02\x00\x00\xf7", 8) == LUMI_KEYS_OK && packets == 1 && packet_length == 8);
}

static void test_resync(void)
{
    setup(0, 0);
    lumi_queue_append(&nordic_in, (const uint8_t *)"\x20\x09\x90\x3c\x64\x08\x80\x3c\x00", 9);
    assert(nordic() == LUMI_KEYS_OK);
    assert(event_count == 2 && events[0].a == 0x903C64 && events[1].a == 0x803C00);
    /* With three bytes or fewer left the queue is emptied, its write offset too. */
    setup(0, 0);
    lumi_queue_append(&nordic_in, (const uint8_t *)"\x20\x01\x02\x03\x04", 5);
    assert(nordic() == LUMI_KEYS_OK);
    assert(nordic_in.read == 0 && nordic_in.write == 0 && event_count == 0);
}

static void test_replies(void)
{
    static const uint8_t program[] = {0xF0, 0x00, 0x21, 0x10, 0x4A, 0x01, 0xF7};
    static const char serial_events[] = "\x04\xf0\x00\x21\x04\x10\x48\x41\x04\x42\x43\x44\x04\x45\x46\x47"
                                        "\x04\x48\x49\x4a\x04\x4b\x4c\x4d\x04\x4e\x4f\x50\x04\x51\x52\x53"
                                        "\x06\x54\xf7\x00";
    static const uint32_t writes[][2] = {
        {LUMI_MIDI_IN_FLASH_KEYR, 0x45670123u}, {LUMI_MIDI_IN_FLASH_KEYR, 0xCDEF89ABu},
        {LUMI_MIDI_IN_FLASH_CR, 0x1}, {LUMI_MIDI_IN_FLASH_CR, 0x201}, {LUMI_MIDI_IN_FLASH_CR, 0x201},
        {LUMI_MIDI_IN_OTP, 1}, {LUMI_MIDI_IN_FLASH_CR, 0x80000201u},
    };
    unsigned int i, n;

    /* 0x52: the save, and its reply to the Nordic. */
    setup(0, 0);
    assert(routed(0, "\xf0\x00\x21\x10\x52\xf7", 6) == LUMI_KEYS_OK);
    assert(in.saving == 1 && saves == 1);
    expect(&nordic_out, "\x04\xf0\x00\x21\x07\x10\x52\xf7", 8);

    /* 0x48: 20 serial bytes read in order; the router, past the collector,
     * queues the reply to the Nordic, and while USB is active to USB too. */
    for (i = 0; i < 20; ++i)
        serial[i] = (uint8_t)(0x41 + i);
    assert(routed(0, "\xf0\x00\x21\x10\x48\xf7", 6) == LUMI_KEYS_OK);
    assert(access_count == 20);
    for (i = 0; i < 20; ++i)
        assert(!accesses[i].write && accesses[i].address == LUMI_MIDI_IN_SERIAL + i);
    assert(out.sysex_length == 0 && lumi_queue_used(&usb_out) == 0);
    expect(&nordic_out, serial_events, 36);
    setup(1, 0);
    for (i = 0; i < 20; ++i)
        serial[i] = (uint8_t)(0x41 + i);
    assert(routed(0, "\xf0\x00\x21\x10\x48\xf7", 6) == LUMI_KEYS_OK);
    expect(&usb_out, serial_events, 36);
    expect(&nordic_out, serial_events, 36);

    /* 0x4A programs the blank OTP word, then locks with PG still set. */
    setup(0, 0);
    assert(routed(0, program, sizeof program) == LUMI_KEYS_OK);
    assert(otp == 1 && flash_cr == 0x80000201u);
    /* Its reply, without USB, reaches no queue. */
    assert(out.sysex_length == 0 && lumi_queue_used(&nordic_out) == 0 && lumi_queue_used(&usb_out) == 0);
    for (i = n = 0; i < access_count; ++i) {
        if (!accesses[i].write)
            continue;
        assert(n < sizeof writes / sizeof writes[0]);
        assert(accesses[i].address == writes[n][0] && accesses[i].value == writes[n][1]);
        ++n;
    }
    assert(n == sizeof writes / sizeof writes[0]);
    /* Not blank: no write. Above 2: not even a read. */
    access_count = 0;
    assert(routed(0, program, sizeof program) == LUMI_KEYS_OK);
    assert(access_count == 1 && reads_of(LUMI_MIDI_IN_OTP) == 1);
    access_count = 0;
    otp = 0xFFFFFFFFu;
    assert(routed(0, "\xf0\x00\x21\x10\x4a\x03\xf7", 7) == LUMI_KEYS_OK && access_count == 0);

    /* 0x78 3C 31 runs the handler twice. */
    setup(0, 0);
    otp = 0x55;
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3c\x31\xf7", 8) == LUMI_KEYS_OK);
    assert(reads_of(LUMI_MIDI_IN_OTP) == 2 && access_count == 2);
}

static void test_leds(void)
{
    uint8_t led[] = {0xF0, 0x00, 0x21, 0x10, 0x2B, 3, 0, 0x7F, 0x00, 0x01, 0xF7};
    static const uint8_t reply[] = {0x04, 0xF0, 0x00, 0x21, 0x04, 0x10, 0x2B, 0x02,
                                    0x04, 0x00, 0x7F, 0x00, 0x06, 0x01, 0xF7, 0x00};
    uint8_t drained[64];
    unsigned int k;

    setup(0, 0);
    assert(routed(0, led, sizeof led) == LUMI_KEYS_OK);
    assert(in.leds[0][3] == 0xFFFE0002u && in.leds[1][3] == 0xFF000000u && lumi_queue_used(&nordic_out) == 0);
    /* Only key 2 of layer 1 replies. */
    led[5] = 2;
    led[6] = 1;
    assert(routed(0, led, sizeof led) == LUMI_KEYS_OK && in.leds[1][2] == 0xFFFE0002u);
    expect(&nordic_out, reply, sizeof reply);
    /* A key above 23: the whole layer. */
    led[5] = 30;
    led[8] = 0x40;
    assert(routed(0, led, sizeof led) == LUMI_KEYS_OK);
    for (k = 0; k < LUMI_MIDI_IN_LEDS; ++k)
        assert(in.leds[1][k] == 0xFFFE8002u);
    assert(in.leds[0][0] == 0xFF000000u && lumi_queue_used(&nordic_out) == 16);
    /* A layer above 1: both. */
    led[5] = 5;
    led[6] = 9;
    led[9] = 0;
    assert(routed(0, led, sizeof led) == LUMI_KEYS_OK);
    assert(in.leds[0][5] == 0xFFFE8000u && in.leds[1][5] == 0xFFFE8000u && in.leds[0][6] == 0xFF000000u);
    assert(lumi_queue_used(&nordic_out) == 32);
    /* Not 11 bytes: nothing. */
    assert(routed(0, "\xf0\x00\x21\x10\x2b\x01\x00\xf7", 8) == LUMI_KEYS_OK && in.leds[0][1] == 0xFF000000u);
    /* After 0x71 5 the handler runs twice: two replies. */
    lumi_queue_read(&nordic_out, drained, lumi_queue_used(&nordic_out));
    in.state71 = 5;
    led[5] = 2;
    led[6] = 1;
    assert(routed(0, led, sizeof led) == LUMI_KEYS_OK && lumi_queue_used(&nordic_out) == 32);
}

static void test_commands(void)
{
    uint8_t m[24] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x19, 0, 0xF7};
    int32_t value;
    unsigned int i;

    setup(1, 0);
    value = settable(13, 5);
    m[7] = 5;
    assert(routed(0, m, 9) == LUMI_KEYS_OK && lumi_config_table_value(&table, 13) == value);
    m[6] = 0x36;
    m[7] = 9;
    assert(routed(0, m, 9) == LUMI_KEYS_OK && lumi_topology_record(&topology, 0)[0x15] == 9);
    m[6] = 0x37;
    m[7] = 2;
    assert(routed(0, m, 9) == LUMI_KEYS_OK);
    assert(lumi_topology_record(&topology, 0)[LUMI_TOPOLOGY_FLAGS] == 1 && in.settings_changed == 1);
    m[6] = 0x35;
    assert(routed(0, m, 9) == LUMI_KEYS_OK);
    m[6] = 0x3C;
    m[7] = 4;
    assert(routed(0, m, 9) == LUMI_KEYS_OK);
    m[6] = 0x3D;
    assert(routed(0, m, 9) == LUMI_KEYS_OK);
    assert(button_count == 3 && buttons[0][0] == 0 && buttons[0][1] == 1);
    assert(buttons[1][0] == 4 && buttons[1][1] == 1 && buttons[2][0] == 4 && buttons[2][1] == 0);
    /* 0x3F: four bytes scaled to 0..255, packed. */
    m[6] = 0x3F;
    m[7] = 0x7F;
    m[8] = 0x00;
    m[9] = 0x40;
    m[10] = 0x7F;
    m[11] = 0xF7;
    value = settable(0x22, (int32_t)0xFF0080FFu);
    assert(routed(0, m, 12) == LUMI_KEYS_OK && lumi_config_table_value(&table, 0x22) == value);
    /* 0x30: 16 bytes unchecked. */
    m[6] = 0x30;
    for (i = 0; i < 16; ++i)
        m[7 + i] = (uint8_t)(i + 1);
    m[23] = 0xF7;
    assert(routed(0, m, 24) == LUMI_KEYS_OK && in.settings[0] == 1 && in.settings[15] == 16);
    /* Ignored commands stay; others go on to the host. */
    assert(lumi_queue_used(&usb_out) == 0);
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3d\x0e\x00\xf7", 9) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb_out) == 0);
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3d\x50\x00\xf7", 9) == LUMI_KEYS_OK);
    expect(&usb_out, "\x04\xf0\x00\x21\x04\x10\x78\x3d\x07\x50\x00\xf7", 12);
    /* A command whose data bytes lie past the readable bytes. */
    assert(routed(0, "\xf0\x00\x21\x10\x78\x3d\x30\x09\xf7", 9) == LUMI_KEYS_UNSUPPORTED);
    assert(in.settings[0] == 1);

    /* 0x32: the soft disconnect, three ticks, the global interrupt. */
    access_count = 0;
    in.usb_word = 7;
    m[6] = 0x32;
    m[7] = 0;
    m[8] = 0xF7;
    assert(routed(0, m, 9) == LUMI_KEYS_OK);
    assert(dctl == 2 && gahbcfg == 0 && in.usb_connected == 0 && in.usb_word == 0);
    assert(reads_of(LUMI_MIDI_IN_TICK) == 4 && accesses[2].address == LUMI_MIDI_IN_TICK);
    assert(accesses[access_count - 1].address == OTG + LUMI_MIDI_IN_OTG_GAHBCFG && accesses[access_count - 1].write);
    m[7] = 1;
    assert(routed(0, m, 9) == LUMI_KEYS_OK && dctl == 0 && gahbcfg == 1 && in.usb_connected == 1);
}

static void test_asked(void)
{
    static const uint8_t answer[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3E, 0x2D, 0x03, 0xF7};

    setup(1, 1);
    /* Unasked, the Nordic's answer only sets the mode. */
    assert(routed(0, answer, sizeof answer) == LUMI_KEYS_OK);
    assert(in.mode == 3 && in.usb_mode == 1 && lumi_queue_used(&usb_out) == 0);
    /* The host asks: on to the Nordic. */
    assert(routed(1, "\xf0\x00\x21\x10\x78\x3c\x2d\xf7", 8) == LUMI_KEYS_OK && in.asked_2d == 1);
    expect(&nordic_out, "\x04\xf0\x00\x21\x04\x10\x78\x3c\x06\x2d\xf7\x00", 12);
    /* Its answer goes to the host, once. */
    assert(routed(0, answer, sizeof answer) == LUMI_KEYS_OK && in.asked_2d == 0);
    expect(&usb_out, "\x04\xf0\x00\x21\x04\x10\x78\x3e\x07\x2d\x03\xf7", 12);
    assert(routed(0, answer, sizeof answer) == LUMI_KEYS_OK && lumi_queue_used(&usb_out) == 0);
}

static void test_71_and_wrapped(void)
{
    uint8_t data[4];

    /* From USB, 0x71 goes to the Nordic twice. */
    setup(0, 0);
    assert(routed(1, "\xf0\x00\x21\x10\x71\x05\xf7", 7) == LUMI_KEYS_OK && in.state71 == 5);
    expect(&nordic_out, "\x04\xf0\x00\x21\x04\x10\x71\x05\x05\xf7\x00\x00"
                        "\x04\xf0\x00\x21\x04\x10\x71\x05\x05\xf7\x00\x00", 24);
    assert(routed(1, "\xf0\x00\x21\x10\x71\x06\xf7", 7) == LUMI_KEYS_OK && in.state71 == 5);

    /* A wrapped note: LittleFoot, and on a USB master the port's channels. */
    setup(0, 0);
    assert(routed(0, "\xf0\x02\x10\x3c\x64\xf7", 6) == LUMI_KEYS_OK);
    assert(event_count == 1 && events[0].a == 0x903C64 && in.activity == 1234);
    assert(lumi_queue_used(&usb_out) == 0);
    assert(routed(0, "\xf0\x02\x30\x07\x64\xf7", 6) == LUMI_KEYS_OK && event_count == 1);
    setup(1, 1);
    assert(routed(0, "\xf0\x02\x10\x3c\x64\xf7", 6) == LUMI_KEYS_OK && event_count == 1);
    assert(lumi_queue_used(&usb_out) == 4);
    lumi_queue_read(&usb_out, data, 4);
    assert(data[0] == 0x09 && (data[1] & 0xF0) == 0x90 && data[2] == 0x3C && data[3] == 0x64);
    assert(out.ports[2] == 0xF1);
}

static uint32_t put_uid(uint8_t *m, uint32_t o, uint32_t uid)
{
    m[o] = (uint8_t)(uid >> 21 & 0x7F);
    m[o + 1] = (uint8_t)(uid >> 14 & 0x7F);
    m[o + 2] = (uint8_t)(uid >> 7 & 0x7F);
    m[o + 3] = (uint8_t)(uid & 0x7F);
    return o + 4;
}

/* A one-block topology message: this block, with the given flags. */
static uint16_t solo(uint8_t *m, uint8_t flags)
{
    static const uint8_t header[] = {0xF0, 0x00, 0x21, 0x10, 0x75, 0x30, 0, 1, 1, 0x40, 0x40};
    uint32_t i, o = sizeof header;
    uint8_t check;

    memcpy(m, header, sizeof header);
    o = put_uid(m, o, 0x1234);
    m[o++] = 0;
    m[o++] = 0;
    m[o++] = flags;
    m[o++] = 0x10;
    m[o++] = 0;
    m[o++] = 15;
    m[o++] = 1;
    for (i = 0; i < 16; ++i)
        m[o++] = (uint8_t)"LKB0000000000001"[i];
    m[o++] = 0;
    m[o++] = 0;
    m[o++] = 0;
    check = (uint8_t)o;
    for (i = 0; i < o; ++i)
        check = (uint8_t)((check << 1 | check >> 7) ^ m[i]);
    m[o] = check & 0x7F;
    m[o + 1] = 0xF7;
    return (uint16_t)(o + 2);
}

static void test_topology(void)
{
    uint8_t m[64];
    uint16_t length;

    /* Master: the notes and channel slots of ports whose blocks are gone end. */
    setup(1, 0);
    out.ports[0xA1] = 5;
    out.ports[0xA2] = 2;
    out.ports[0xA3] = 60;
    out.ports[0x41] = 5;
    out.ports[0x42] = 2;
    out.ports[0x43] = 0x80;
    length = solo(m, 0x06);
    assert(lumi_midi_in_route(&in, 0, m, length, &env) == LUMI_KEYS_OK);
    assert(lumi_topology_count(&topology) == 1 && lumi_topology_master(&topology) == 1);
    /* The recompute ran: a single block's uid is block id 0. */
    assert(memcmp(topology.image + LUMI_TOPOLOGY_BLOCK_IDS,
                  lumi_topology_record(&topology, 0) + LUMI_TOPOLOGY_UID, 4) == 0);
    assert(in.topology_due == 1 && in.usb_cluster == 0);
    expect(&usb_out, "\x08\x82\x3c\x01", 4);
    assert(out.ports[0xA1] == 0 && out.ports[0xA2] == 0xFF && out.ports[0x41] == 0 && out.ports[0x43] == 0);
    assert(lumi_queue_used(&nordic_out) == 0);

    /* Not master: the topology is due all the same; the USB flag selects the
     * cluster word. */
    setup(1, 0);
    out.ports[0xA1] = 5;
    out.ports[0xA2] = 2;
    length = solo(m, 0x04);
    assert(lumi_midi_in_route(&in, 0, m, length, &env) == LUMI_KEYS_OK);
    assert(in.topology_due == 1 && in.usb_cluster == 1 && out.ports[0xA2] == 2);
    assert(lumi_queue_used(&usb_out) == 0);
    /* Unchanged: nothing due, the word written again. */
    in.topology_due = 0;
    in.usb_cluster = 9;
    topology.image[LUMI_TOPOLOGY_BLOCK_IDS + 4 * 63] = 0xAA; /* a recompute clears it */
    assert(lumi_midi_in_route(&in, 0, m, length, &env) == LUMI_KEYS_OK);
    assert(in.topology_due == 0 && in.usb_cluster == 1);
    assert(topology.image[LUMI_TOPOLOGY_BLOCK_IDS + 4 * 63] == 0xAA);
}

static void test_overflow(void)
{
    unsigned int i;

    /* A code 4 start can fill the buffer; the USB parser's later bytes run on
     * into the Nordic parser's buffer. */
    setup(0, 0);
    feed(&usb_in, 0x0F, 0xF0, 0, 0);
    assert(usb() == LUMI_KEYS_OK);
    for (i = 1; i < LUMI_MIDI_IN_BUFFER - 3; ++i) {
        feed(&usb_in, 0x0F, 0x01, 0, 0);
        assert(usb() == LUMI_KEYS_OK);
    }
    assert(in.usb.length == LUMI_MIDI_IN_BUFFER - 3);
    feed(&usb_in, 0x04, 0xF0, 0x02, 0x03);
    assert(usb() == LUMI_KEYS_OK);
    assert(in.usb.length == LUMI_MIDI_IN_BUFFER && in.usb.state == 3 && in.usb.sysex == 1);
    feed(&usb_in, 0x0F, 0x55, 0, 0);
    assert(usb() == LUMI_KEYS_OK);
    assert(in.usb.length == LUMI_MIDI_IN_BUFFER + 1 && in.buffer[LUMI_MIDI_IN_BUFFER] == 0x55);

    /* Past the Nordic parser's buffer stock writes other RAM. */
    setup(0, 0);
    feed(&nordic_in, 0x0F, 0xF0, 0, 0);
    assert(nordic() == LUMI_KEYS_OK);
    for (i = 1; i < LUMI_MIDI_IN_BUFFER - 3; ++i) {
        feed(&nordic_in, 0x0F, 0x01, 0, 0);
        assert(nordic() == LUMI_KEYS_OK);
    }
    feed(&nordic_in, 0x04, 0xF0, 0x02, 0x03);
    feed(&nordic_in, 0x0F, 0x55, 0, 0);
    feed(&nordic_in, 0x09, 0x90, 60, 100);
    assert(nordic() == LUMI_KEYS_UNSUPPORTED);
    assert(in.nordic.length == LUMI_MIDI_IN_BUFFER && lumi_queue_used(&nordic_in) == 4 && event_count == 0);
}

int main(void)
{
    test_boot();
    test_short();
    test_rpn();
    test_clock();
    test_forwarding();
    test_sysex();
    test_resync();
    test_replies();
    test_leds();
    test_commands();
    test_asked();
    test_71_and_wrapped();
    test_topology();
    test_overflow();
    puts("lumi_midi_in tests passed");
    return 0;
}
