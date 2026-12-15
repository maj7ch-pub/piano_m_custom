/* The USB batch u1 (docs/fixes/u1.md), built with the fixes on: for each of U4, U13 and U8,
 * the faulty case's new result and a well-formed neighbour that keeps stock's. The register
 * model is tests/test_fix_usb.c's with two of the core's own behaviours added: GINTSTS is
 * cleared by the ones written to it, and a SETUP packet ends a STALL on EP0.
 */
#include "lumi_fix.h"
#include "lumi_usb.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CORE 0x40040000u
#define GRSTCTL 0x010u
#define GINTSTS 0x014u
#define GRXSTSP 0x020u
#define DCFG 0x800u
#define DIEPMSK 0x810u
#define DAINT 0x818u
#define DIEPCTL0 0x900u
#define DIEPINT0 0x908u
#define DIEPTSIZ0 0x910u
#define DOEPCTL0 0xB00u
#define DOEPINT0 0xB08u
#define DOEPTSIZ0 0xB10u
#define FIFO0 0x1000u
#define STALL 0x200000u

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
/* Flags the bus raises right after the next read of GINTSTS. */
static uint32_t raised;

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
    return address >= CORE + FIFO0 && address < CORE + 0x20000u;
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
    if (address == CORE + GINTSTS) {
        *reg(address) |= raised;
        raised = 0;
    }
    record('r', address, value);
    return value;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    if (address == CORE + GINTSTS)
        *reg(address) &= ~value;
    else if (!is_fifo(address))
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

static uint32_t get(uint32_t offset)
{
    return *reg(CORE + offset);
}

/* How often the trace holds kind at the register (value too, unless ~0). */
static unsigned int seen(char kind, uint32_t offset, uint32_t value)
{
    unsigned int i, n = 0;

    assert(traced <= sizeof trace / sizeof trace[0]);
    for (i = 0; i < traced; ++i)
        if (trace[i].kind == kind && trace[i].address == CORE + offset && (value == ~0u || trace[i].value == value))
            ++n;
    return n;
}

/* The words written to EP0 IN's FIFO. */
static unsigned int fifo_words(void)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced; ++i)
        n += trace[i].kind == 'w' && is_fifo(trace[i].address);
    return n;
}

/* The interrupt with these flags set, and `late` raised after the handler's read of them. */
static int irq_late(uint32_t gintsts, uint32_t late)
{
    set(GINTSTS, gintsts);
    raised = late;
    traced = 0;
    return lumi_usb_irq(&usb, &usb_env);
}

static int irq(uint32_t gintsts)
{
    return irq_late(gintsts, 0);
}

/* A SETUP packet through RXFLVL, as the core takes it (a STALL on EP0 ends), then its
 * request through OEPINT. */
static void request(uint32_t w0, uint32_t w1)
{
    set(DIEPCTL0, get(DIEPCTL0) & ~STALL);
    set(DOEPCTL0, get(DOEPCTL0) & ~STALL);
    assert(status_at == status_n && word_at == word_n);
    status_n = status_at = word_n = word_at = 0;
    statuses[status_n++] = 8u << 4 | 6u << 17;
    words[word_n++] = w0;
    words[word_n++] = w1;
    assert(irq(0x10u) == LUMI_KEYS_OK);
    set(DAINT, 0x10000u);
    set(DOEPINT0, 8);
    assert(irq(0x80000u) == LUMI_KEYS_OK);
    set(DAINT, 0);
    set(DOEPINT0, 0);
}

/* EP0 IN's transfer complete, through IEPINT. */
static void sent(void)
{
    set(DAINT, 1);
    set(DIEPINT0, 1);
    assert((get(DIEPMSK) & 1) != 0);
    assert(irq(0x40000u) == LUMI_KEYS_OK);
    set(DAINT, 0);
    set(DIEPINT0, 0);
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

/* U4: a flag's clear writes that flag alone. Stock reads GINTSTS again and writes back all
 * it holds, so a flag the bus raised since the handler's own read is cleared unhandled. */
static void test_u4_flag_alone(void)
{
    usb_boot();
    /* A bus reset raised while the handler clears a start of frame: still set after it,
     * and handled by the next run. */
    usb.configured = 1;
    assert(irq_late(8u, 0x1000u) == LUMI_KEYS_OK);
    assert(seen('r', GINTSTS, ~0u) == 1 && seen('w', GINTSTS, ~0u) == 1 && seen('w', GINTSTS, 8u) == 1);
    assert(get(GINTSTS) == 0x1000u && usb.configured == 1);
    traced = 0;
    assert(lumi_usb_irq(&usb, &usb_env) == LUMI_KEYS_OK);
    assert(get(GINTSTS) == 0 && usb.configured == 0 && seen('w', GINTSTS, 0x1000u) == 1);
    assert(get(DOEPTSIZ0) == 0x60080018u);
    /* Enumeration done raised while the reset is handled: kept the same way. */
    assert(irq_late(0x1000u, 0x2000u) == LUMI_KEYS_OK);
    assert(get(GINTSTS) == 0x2000u && seen('r', GINTSTS, ~0u) == 1);
    traced = 0;
    assert(lumi_usb_irq(&usb, &usb_env) == LUMI_KEYS_OK);
    assert(get(GINTSTS) == 0 && seen('w', GINTSTS, 0x2000u) == 1 && seen('w', GINTSTS, ~0u) == 1);
    /* The neighbours, stock's result: every flag the handler read is handled and cleared in
     * that run, one write each. */
    usb.configured = 1;
    assert(irq(0xC0303C0Au) == LUMI_KEYS_OK);
    assert(get(GINTSTS) == 0 && usb.configured == 0);
    assert(seen('r', GINTSTS, ~0u) == 1 && seen('w', GINTSTS, ~0u) == 10);
    assert(seen('w', GINTSTS, 8u) == 1 && seen('w', GINTSTS, 0x400u) == 1 && seen('w', GINTSTS, 0x800u) == 1);
    assert(seen('w', GINTSTS, 0x1000u) == 1 && seen('w', GINTSTS, 0x2000u) == 1);
    assert(seen('w', GINTSTS, 0x80000000u) == 1 && seen('w', GINTSTS, 0x40000000u) == 1);
    assert(seen('w', GINTSTS, 2u) == 1 && seen('w', GINTSTS, 0x100000u) == 1 && seen('w', GINTSTS, 0x200000u) == 1);
    /* A flag the handler has no clear for is left, as by stock when it comes alone. */
    assert(irq(0x8000u) == LUMI_KEYS_OK);
    assert(get(GINTSTS) == 0x8000u && seen('w', GINTSTS, ~0u) == 0);
}

/* EP0 as a refusal leaves it: both directions stalled, IN before OUT, then EP0 OUT set to
 * take the next SETUP, with nothing sent. */
static void refused(uint32_t w0, uint32_t w1)
{
    unsigned int i, in_at = 0, out_at = 0;

    request(w0, w1);
    assert((get(DIEPCTL0) & STALL) != 0 && (get(DOEPCTL0) & STALL) != 0);
    assert(seen('r', DIEPCTL0, ~0u) == 1 && seen('w', DIEPCTL0, ~0u) == 1);
    assert(seen('w', DIEPTSIZ0, ~0u) == 0 && fifo_words() == 0);
    for (i = 0; i < traced; ++i) {
        if (trace[i].kind == 'w' && trace[i].address == CORE + DIEPCTL0)
            in_at = i;
        if (trace[i].kind == 'w' && trace[i].address == CORE + DOEPCTL0 && (trace[i].value & STALL) != 0)
            out_at = i;
    }
    assert(in_at < out_at);
    assert(get(DOEPTSIZ0) == 0x60080018u);
    assert(trace[traced - 1].kind == 'w' && trace[traced - 1].address == CORE + DOEPTSIZ0);
}

/* U13: a refused request stalls EP0 IN too. Stock stalls EP0 OUT alone, so the IN stage of
 * a refused request is not answered. */
static void test_u13_stall_in(void)
{
    usb_boot();
    refused(0x06000680u, 0x000A0000u); /* GET_DESCRIPTOR, the device qualifier */
    /* The neighbour, stock's: the next request is taken and answered, with no STALL. */
    request(0x01000680u, 0x00120000u); /* the device descriptor */
    assert(seen('w', DIEPTSIZ0, 0x80012u) == 1 && fifo_words() == 5 && seen('w', FIFO0, 0x01100112u) == 1);
    assert((get(DIEPCTL0) & 0x84200000u) == 0x84000000u && (get(DOEPCTL0) & STALL) == 0);
    sent();
    assert(seen('w', DOEPTSIZ0, 0x2000000u) == 1 && (get(DOEPCTL0) & 0x84200000u) == 0x84000000u);
    refused(0x03EE0680u, 0x00120000u); /* string 0xEE */
    refused(0x00020900u, 0);           /* SET_CONFIGURATION 2 */
    refused(0x00000C82u, 0x00020082u); /* SYNCH_FRAME */
    refused(0x00010300u, 0);           /* SET_FEATURE, remote wake-up */
    /* The neighbours: requests stock takes leave EP0 without a STALL. */
    request(0x00050500u, 0); /* SET_ADDRESS 5 */
    assert((get(DIEPCTL0) & STALL) == 0 && (get(DOEPCTL0) & STALL) == 0 && seen('w', DIEPTSIZ0, 0x80000u) == 1);
    request(0x00010900u, 0); /* SET_CONFIGURATION 1 */
    assert((get(DIEPCTL0) & STALL) == 0 && (get(DOEPCTL0) & STALL) == 0 && usb.configured == 1);
}

/* The request's answer: n bytes, the first word of EP0 IN's FIFO `value`; then the transfer's
 * end takes the status stage and sends nothing more. */
static void answered(uint32_t w0, uint32_t w1, uint32_t n, uint32_t value)
{
    request(w0, w1);
    assert(seen('w', DIEPTSIZ0, ~0u) == 1 && seen('w', DIEPTSIZ0, 0x80000u | n) == 1);
    assert(fifo_words() == (n != 0) && seen('w', FIFO0, value) == (n != 0));
    assert((get(DIEPCTL0) & 0x84200000u) == 0x84000000u && (get(DOEPCTL0) & STALL) == 0);
    sent();
    assert(seen('w', DIEPTSIZ0, ~0u) == 0 && fifo_words() == 0);
    assert(seen('w', DOEPTSIZ0, 0x2000000u) == 1 && (get(DOEPCTL0) & 0x84000000u) == 0x84000000u);
}

/* U8: GET_STATUS, GET_CONFIGURATION and GET_INTERFACE send their bytes. Stock sends a
 * zero-length packet for each. */
static void test_u8_answers(void)
{
    usb_boot();
    answered(0x00000080u, 0x00020000u, 2, 0); /* the device's status */
    answered(0x00000880u, 0x00010000u, 1, 0); /* GET_CONFIGURATION before one is set */
    request(0x00010900u, 0);                  /* SET_CONFIGURATION 1 */
    sent();
    answered(0x00000880u, 0x00010000u, 1, 1);
    answered(0x00000080u, 0x00020000u, 2, 0);
    answered(0x00000081u, 0x00020001u, 2, 0); /* interface 1's status */
    answered(0x00000082u, 0x00020001u, 2, 0); /* OUT 1's */
    answered(0x00000082u, 0x00020082u, 2, 0); /* IN 2's */
    request(0x00000302u, 0x00000001u);        /* SET_FEATURE, OUT 1's halt */
    sent();
    answered(0x00000082u, 0x00020001u, 2, 1);
    answered(0x00000082u, 0x00020082u, 2, 0);
    request(0x00000102u, 0x00000001u); /* CLEAR_FEATURE */
    sent();
    answered(0x00000082u, 0x00020001u, 2, 0);
    answered(0x00000A81u, 0x00010001u, 1, 0); /* GET_INTERFACE */
    request(0x00010B01u, 0x00000001u);        /* SET_INTERFACE, alternate 1 */
    sent();
    answered(0x00000A81u, 0x00010001u, 1, 1);
    /* No more bytes than wLength asks. */
    answered(0x00000080u, 0x00010000u, 1, 0);
    answered(0x00000080u, 0x00000000u, 0, 0);
    answered(0x00000880u, 0x00400000u, 1, 1);
    /* The neighbours, stock's: a descriptor in two packets, and a request without data. */
    request(0x02000680u, 0x00FF0000u); /* the configuration, 0x52 bytes */
    assert(seen('w', DIEPTSIZ0, 0x80040u) == 1 && fifo_words() == 16);
    sent();
    assert(seen('w', DIEPTSIZ0, 0x80012u) == 1 && fifo_words() == 5 && seen('w', DOEPTSIZ0, ~0u) == 0);
    sent();
    assert(seen('w', DIEPTSIZ0, ~0u) == 0 && seen('w', DOEPTSIZ0, 0x2000000u) == 1);
    /* A descriptor the host leaves after its first packet does not go on after an answer. */
    request(0x02000680u, 0x00FF0000u);
    assert(seen('w', DIEPTSIZ0, 0x80040u) == 1 && usb.ep0_left == 0x12);
    answered(0x00000880u, 0x00010000u, 1, 1);
    request(0x00000900u, 0); /* SET_CONFIGURATION 0 */
    assert(seen('w', DIEPTSIZ0, 0x80000u) == 1 && fifo_words() == 0 && usb.configured == 0);
    /* A GET_STATUS stock refuses stays refused. */
    request(0x00000082u, 0x00020003u);
    assert((get(DOEPCTL0) & STALL) != 0 && seen('w', DIEPTSIZ0, ~0u) == 0);
}

int main(void)
{
    test_u4_flag_alone();
    test_u13_stall_in();
    test_u8_answers();
    puts("fix_u1: U4, U13, U8 pass");
    return 0;
}
