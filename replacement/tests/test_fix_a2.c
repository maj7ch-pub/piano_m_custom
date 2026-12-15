/* The second stage's batch a2 (docs/fixes/a2.md), built with the fixes on: for each fix,
 * the faulty input's new result and a well-formed neighbour that keeps stock's. The USB
 * register model is tests/test_fix_usb.c's, the LED bus model tests/test_lumi_leds.c's.
 */
#include "lumi_fix.h"
#include "lumi_leds.h"
#include "lumi_usb.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- the USB core ---- */

#define CORE 0x40040000u
#define GRSTCTL 0x010u
#define GINTSTS 0x014u
#define GRXSTSP 0x020u
#define DCFG 0x800u
#define DAINT 0x818u
#define DOEPINT(n) (0xB08u + 0x20u * (n))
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

/* The reader of OUT 1's ring: nobody, so the ring fills. */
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

static void bus_reset(void)
{
    assert(irq(0x1000u) == LUMI_KEYS_OK);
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
    bus_reset();
}

/* OUT 1 data of count bytes through RXFLVL, its FIFO words numbered from first. Returns the
 * FIFO words read; the model has no flush, so the words left are dropped here. */
static unsigned int out1(uint32_t count, uint32_t first)
{
    uint32_t i;
    unsigned int n;

    receive_status(1u | count << 4 | 2u << 17);
    for (i = 0; i < (count + 3) / 4; ++i)
        receive_word(first + i);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    /* The interrupt is masked for the entry and unmasked after it, whatever the entry. */
    assert(seen('w', CORE + 0x018u, ~0u) == 2);
    for (i = 0, n = 0; i < traced; ++i)
        n += trace[i].kind == 'r' && is_fifo(trace[i].address);
    word_at = word_n; /* what was not read is the next test's to give */
    return n;
}

static unsigned int flushes(void)
{
    return seen('w', CORE + GRSTCTL, 0x10u);
}

/* U7, with I1 and U21: the room is tested for the bytes appended. Stock tests it for the
 * word count, so a ring with room for a quarter of the data takes all of it: the write
 * offset passes the read offset and the ring's contents are lost (at 1020 of 1023 bytes
 * used, four more bytes leave it empty). */
static void test_u7_room_in_bytes(void)
{
    lumi_queue *ring = &usb.rings[0];
    uint8_t bytes[8];
    unsigned int k;

    usb_boot();
    assert(LUMI_FIX_U7 && LUMI_USB_RING == 0x400);
    /* The neighbours, stock's: data with room goes to the ring whole, up to the last byte
     * the ring holds. */
    for (k = 0; k < 14; ++k) {
        assert(out1(64, 0x100u * k) == 16 && flushes() == 0);
        assert(lumi_queue_used(ring) == 64 * (k + 1));
    }
    assert(out1(60, 0xE00u) == 15 && flushes() == 0 && lumi_queue_used(ring) == 956);
    assert(out1(64, 0xF00u) == 16 && flushes() == 0 && lumi_queue_used(ring) == 1020);
    /* Four bytes more: 1021 by stock's count, 1024 in the ring. Dropped by the flush, the
     * ring as it was. */
    assert(out1(4, 0x55555555u) == 0 && flushes() == 1 && lumi_queue_used(ring) == 1020);
    /* 64 bytes more: 1036 by stock's count below the ring's size too once some are read. */
    lumi_queue_read(ring, bytes, 8);
    assert(bytes[0] == 0 && bytes[4] == 1 && lumi_queue_used(ring) == 1012);
    assert(out1(64, 0x66666600u) == 0 && flushes() == 1 && lumi_queue_used(ring) == 1012);
    /* The neighbour: eight bytes fit, by both counts. */
    assert(out1(8, 0x77777700u) == 2 && flushes() == 0 && lumi_queue_used(ring) == 1020);
    /* Nothing was lost or put out of order: the words in the order they came. */
    for (k = 2; k < 257; ++k) {
        lumi_queue_read(ring, bytes, 4);
        if (k < 14 * 16)
            assert(bytes[0] == k % 16 && bytes[1] == k / 16 && bytes[2] == 0);
        else if (k < 14 * 16 + 15)
            assert(bytes[0] == k - 14 * 16 && bytes[1] == 0x0E);
        else if (k < 14 * 16 + 31)
            assert(bytes[0] == k - 14 * 16 - 15 && bytes[1] == 0x0F);
        else
            assert(bytes[0] == k - 14 * 16 - 31 && bytes[1] == 0x77 && bytes[3] == 0x77);
    }
    assert(lumi_queue_used(ring) == 0);
}

/* U7's other half: a count that is no multiple of 4. Stock reads count / 4 words and leaves
 * the tail's word in the FIFO, where the next entry's data is taken to start. */
static void test_u7_tail_word(void)
{
    lumi_queue *ring = &usb.rings[0];
    uint8_t bytes[4];
    unsigned int k;

    usb_boot();
    /* Six bytes: the whole word to the ring, the tail's word read and dropped. */
    assert(out1(6, 0xA0u) == 2 && flushes() == 0 && lumi_queue_used(ring) == 4);
    /* One to three bytes: the word read, nothing for the ring. */
    for (k = 1; k < 4; ++k)
        assert(out1(k, 0xB0u) == 1 && flushes() == 0 && lumi_queue_used(ring) == 4);
    /* The neighbour, stock's: the next data starts at its own first word. */
    assert(out1(4, 0xC0u) == 1 && flushes() == 0 && lumi_queue_used(ring) == 8);
    lumi_queue_read(ring, bytes, 4);
    assert(bytes[0] == 0xA0);
    lumi_queue_read(ring, bytes, 4);
    assert(bytes[0] == 0xC0);
    /* Without room for its whole words, such data is dropped by the flush as any other. */
    for (k = 0; k < 15; ++k)
        assert(out1(64, 0) == 16);
    assert(out1(60, 0) == 15 && lumi_queue_used(ring) == 1020);
    assert(out1(7, 0xD0u) == 0 && flushes() == 1 && lumi_queue_used(ring) == 1020);
    /* OUT 2 the same, in its own ring. */
    receive_status(2u | 5u << 4 | 2u << 17);
    receive_word(0xE0u);
    receive_word(0xE1u);
    assert(irq(0x10u) == LUMI_KEYS_OK && word_at == word_n && lumi_queue_used(&usb.rings[1]) == 4);
}

/* U12: SET_ADDRESS puts its address in place of the one DCFG holds. Stock ORs it in, so a
 * second SET_ADDRESS without a bus reset between gives the two addresses ORed. */
static void test_u12_address_replaced(void)
{
    uint32_t rest;

    usb_boot();
    assert(LUMI_FIX_U12);
    /* The neighbour, stock's: after a bus reset the field is 0, and one read and one write
     * of DCFG put the address there. */
    rest = *reg(CORE + DCFG);
    assert((rest & 0x7F0u) == 0);
    assert(request(0x00050500u, 0) == LUMI_KEYS_OK);
    assert(seen('r', CORE + DCFG, rest) == 1 && seen('w', CORE + DCFG, rest | 0x050u) == 1);
    assert(seen('r', CORE + DCFG, ~0u) == 1 && seen('w', CORE + DCFG, ~0u) == 1);
    /* A second one: 0x12, where stock leaves 0x17. The same two accesses. */
    assert(request(0x00120500u, 0) == LUMI_KEYS_OK);
    assert(seen('r', CORE + DCFG, rest | 0x050u) == 1 && seen('w', CORE + DCFG, rest | 0x120u) == 1);
    assert(seen('r', CORE + DCFG, ~0u) == 1 && seen('w', CORE + DCFG, ~0u) == 1);
    /* Address 0, which stock cannot go back to. */
    assert(request(0x00000500u, 0) == LUMI_KEYS_OK);
    assert(*reg(CORE + DCFG) == rest);
    /* wValue's bits past the address stay out of DCFG's other fields, as in stock. */
    assert(request(0xFFFF0500u, 0) == LUMI_KEYS_OK);
    assert(*reg(CORE + DCFG) == (rest | 0x7F0u));
    /* After a bus reset, the first address again. */
    bus_reset();
    assert(*reg(CORE + DCFG) == rest);
    assert(request(0x00030500u, 0) == LUMI_KEYS_OK);
    assert(*reg(CORE + DCFG) == (rest | 0x030u));
}

/* ---- the LED bus ---- */

#define I2C_CR1 0x40005400u
#define I2C_DR 0x40005410u
#define I2C_SR1 0x40005414u
#define I2C_SR2 0x40005418u
#define HISR 0x40026004u
#define HIFCR 0x4002600Cu
#define S7NDTR 0x400260BCu
#define S7PAR 0x400260C0u

static uint32_t i2c_addresses[64], i2c_values[64];
static unsigned int i2c_registers;
static uint8_t answering[128];
static unsigned int ack_delay, polls, busy_reads;
static int busy, starting, acked;
/* Address phases, the STOPs written, the STARTs written on a bus still held, and the address
 * phases no chip answered that ended without a STOP. */
static unsigned int phases, stops, held_starts, left;
static int unanswered;

static uint32_t *i2c_reg(uint32_t address)
{
    unsigned int i;

    for (i = 0; i < i2c_registers; ++i)
        if (i2c_addresses[i] == address)
            return &i2c_values[i];
    assert(i2c_registers < sizeof i2c_addresses / sizeof i2c_addresses[0]);
    i2c_addresses[i2c_registers] = address;
    i2c_values[i2c_registers] = 0;
    return &i2c_values[i2c_registers++];
}

static uint32_t i2c_read(void *context, uint32_t address)
{
    (void)context;
    if (address == I2C_SR1)
        return (starting ? 0x01u : 0) | (acked && polls++ >= ack_delay ? 0x02u : 0) | (!starting ? 0x80u : 0);
    if (address == I2C_SR2) {
        uint32_t value = busy ? 0x02u : 0;

        acked = 0;
        if (busy && ++busy_reads >= 3)
            busy = 0;
        return value;
    }
    if (address == HISR || address == HIFCR)
        return 0;
    return *i2c_reg(address);
}

static void i2c_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    if (address == I2C_CR1) {
        if (value & 0x100u) {
            held_starts += busy != 0;
            left += unanswered;
            unanswered = 0;
            busy = starting = 1;
            busy_reads = 0;
        }
        if (value & 0x200u) {
            ++stops;
            busy = 0;
            unanswered = 0;
        }
        value &= ~0x300u;
    } else if (address == I2C_DR) {
        polls = 0;
        if (starting) {
            starting = 0;
            ++phases;
            acked = answering[(value >> 1) & 0x7Fu];
            unanswered = !acked || ack_delay >= 1000;
        }
    } else if (address == HIFCR) {
        return;
    }
    *i2c_reg(address) = value;
}

static void i2c_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    (void)address;
    (void)value;
}

static const lumi_leds_bus leds_bus = {NULL, i2c_read, i2c_write, i2c_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env leds_env = {LUMI_LEDS_ADDRESS, frame, &leds_bus};
static lumi_leds leds;

/* The constructors, then main's set-up with the given chips answering. */
static void leds_boot(const uint8_t *answer, unsigned int n)
{
    unsigned int i;

    i2c_registers = 0;
    ack_delay = polls = busy_reads = 0;
    busy = starting = acked = unanswered = 0;
    phases = stops = held_starts = left = 0;
    memset(answering, 0, sizeof answering);
    for (i = 0; i < n; ++i)
        answering[answer[i]] = 1;
    lumi_leds_init(&leds);
    assert(lumi_leds_start(&leds, &leds_env) == LUMI_KEYS_OK);
}

/* LED_L3 (held, docs/fixes/a2.md): an address phase no chip answers ends with a STOP. Stock
 * returns without one, and the next START is written on a bus this side still holds. */
static void test_led_l3_stop_after_no_answer(void)
{
    static const uint8_t config0[] = {0x28, 0x2A, 0x2B}, config1[] = {0x35, 0x34, 0x37}, config4[] = {0x30, 0x33};

    assert(LUMI_FIX_LED_L3);
    /* The neighbour, stock's: the first chip probed answers. Four writes, four STOPs. */
    leds_boot(config0, 3);
    assert(phases == 4 && stops == 4 && held_starts == 0 && left == 0);
    /* The probe of 0x28 on a board without it: its STOP, then 0x35 on a free bus. Stock: 7
     * STOPs, and the START for 0x35 on the held bus. */
    leds_boot(config1, 3);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 1);
    assert(phases == 8 && stops == 8 && held_starts == 0 && left == 0);
    /* Three probes without an answer before 0x30's. */
    leds_boot(config4, 2);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 4);
    assert(phases == 4 + 14 && stops == phases && held_starts == 0 && left == 0);
    /* A frame's transfer: answered on the 1000th poll, it goes by DMA and task 1 sends the
     * STOP later, as in stock. */
    leds_boot(config0, 3);
    ack_delay = 999;
    assert(lumi_leds_step(&leds, &leds_env) == LUMI_KEYS_OK);
    assert(*i2c_reg(S7NDTR) == 0x19 && phases == 5 && stops == 4);
    /* Not answered in 1000 polls: no transfer, and the STOP. */
    leds_boot(config0, 3);
    ack_delay = 1000;
    assert(lumi_leds_step(&leds, &leds_env) == LUMI_KEYS_OK);
    assert(*i2c_reg(S7NDTR) == 0 && phases == 5 && stops == 5 && unanswered == 0);
}

int main(void)
{
    test_u7_room_in_bytes();
    test_u7_tail_word();
    test_u12_address_replaced();
    test_led_l3_stop_after_no_answer();
    puts("fix_a2: U7 (U21, I1), U12, LED_L3 pass");
    return 0;
}
