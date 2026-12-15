#include "lumi_usb.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CORE 0x40040000u
#define GRSTCTL 0x010u
#define GINTSTS 0x014u
#define GINTMSK 0x018u
#define GRXSTSP 0x020u
#define DIEPTXF2 0x108u
#define DCFG 0x800u
#define DSTS 0x808u
#define DIEPMSK 0x810u
#define DAINT 0x818u
#define DAINTMSK 0x81Cu
#define DIEPEMPMSK 0x834u
#define DIEPCTL(n) (0x900u + 0x20u * (n))
#define DIEPINT(n) (0x908u + 0x20u * (n))
#define DIEPTSIZ(n) (0x910u + 0x20u * (n))
#define DTXFSTS(n) (0x918u + 0x20u * (n))
#define DOEPCTL(n) (0xB00u + 0x20u * (n))
#define DOEPINT(n) (0xB08u + 0x20u * (n))
#define DOEPTSIZ(n) (0xB10u + 0x20u * (n))
#define FIFO(n) (0x1000u + 0x1000u * (n))

/* The register model: reads return what was written, but GRXSTSP and the
 * FIFOs read from queues and GRSTCTL reports AHB idle and no flush busy. */
typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access trace[1024];
static unsigned int traced, grstctl_reads;
static uint32_t addresses[160], values[160];
static unsigned int registers;
static uint32_t statuses[8], words[32];
static unsigned int status_n, status_at, word_n, word_at;
static int idle;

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
        ++grstctl_reads;
        value = (*reg(address) & ~0x80000031u) | (idle ? 0x80000000u : 0);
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

static uint32_t waited;
static unsigned int inputs;
static lumi_queue *input_ring;
static int input_status;

static void wait(void *context, uint32_t ticks)
{
    (void)context;
    waited += ticks;
}

static int input(void *context, lumi_queue *ring)
{
    (void)context;
    ++inputs;
    input_ring = ring;
    return input_status;
}

static uint32_t base = CORE;
static uint8_t connected;
static uint32_t word;
static lumi_queue nordic;
static uint8_t nordic_buffer[64];
static const lumi_usb_bus bus = {NULL, model_read, model_write, model_write_byte};
static const lumi_usb_hooks hooks = {NULL, wait, input};
static const lumi_usb_env env = {&base, &connected, &word, &nordic, &bus, &hooks};
static lumi_usb usb;

static uint32_t get(uint32_t offset)
{
    return *reg(CORE + offset);
}

static void set(uint32_t offset, uint32_t value)
{
    *reg(CORE + offset) = value;
}

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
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
    return lumi_usb_irq(&usb, &env);
}

/* A SETUP packet through RXFLVL, then its request through OEPINT. */
static int request(uint32_t w0, uint32_t w1)
{
    receive_status(8u << 4 | 6u << 17);
    receive_word(w0);
    receive_word(w1);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(usb.setup_fifo[0] == w0 && usb.setup_fifo[1] == w1);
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
static void boot(void)
{
    registers = traced = grstctl_reads = 0;
    status_n = status_at = word_n = word_at = 0;
    idle = 1;
    waited = inputs = 0;
    input_ring = NULL;
    input_status = LUMI_KEYS_OK;
    connected = 1;
    word = 0;
    lumi_queue_init(&nordic, nordic_buffer, sizeof nordic_buffer);
    lumi_usb_init(&usb);
    set(0x028u, 0x02000200u); /* HNPTXFSIZ */
    set(0x104u, 0x02000400u); /* DIEPTXF1 */
    assert(lumi_usb_start(&usb, &env) == LUMI_KEYS_OK);
    assert(irq(0x1000u) == LUMI_KEYS_OK);
}

static void test_init(void)
{
    lumi_usb_init(&usb);
    assert(usb.configuration[0] == 0x09 && usb.configuration[1] == 0x02 && usb.configuration[2] == 0);
    assert(usb.configuration[0x48] == 0x82 && usb.configuration[0x51] == 0x02);
    assert(usb.ep0_left == 0xFFFFu && usb.pending[0] == 0xFFFFu && usb.pending[1] == 0xFFFFu && usb.age == 10);
    assert(usb.rings[0].size == 0 && usb.rings[1].buffer == NULL && usb.input_set == 0);
    /* The flash blob: strings, a table word each, the device descriptor. */
    assert(lumi_usb_flash[0] == 0x14 && lumi_usb_flash[2] == 'R' && lumi_usb_flash[0x14] == 0x21);
    assert(load32(lumi_usb_flash + 0x36) == CORE + DIEPINT(0));
    assert(load32(lumi_usb_flash + 0x96 + 0x18 * 3 + 0xC) == CORE + DOEPCTL(3));
    assert(lumi_usb_flash[0xF6] == 0x2B && lumi_usb_flash[0x122] == 0x12 && lumi_usb_flash[0x12A] == 0xF4);
    assert(load32(lumi_usb_flash + 0x134) == 0x04090304u);
    assert(load32(lumi_usb_flash + 0x13A) == CORE + DOEPINT(1));
    assert(load32(lumi_usb_flash + 0x13A + 0x18 + 0x10) == CORE + FIFO(2));
    assert(load32(lumi_usb_flash + LUMI_USB_FLASH_SIZE - 4) == 1);
}

static void test_start(void)
{
    boot();
    assert(waited == 50 && usb.input_set == 1 && usb.configuration[2] == 0x52);
    assert(usb.rings[0].size == LUMI_USB_RING && usb.rings[1].buffer == usb.buffers[1]);
    assert(usb.in[3].num == 3 && usb.in[3].is_in == 1 && usb.in[3].tx_fifo == 3 && usb.out[2].is_in == 0);
    assert(get(GINTMSK) == 0x803C3810u);
    assert(get(DIEPTXF2) == ((0x200u + 0x200u + 0x40u) | 0x400000u));
    /* An enabled endpoint is disabled; the soft reset ran. */
    registers = traced = 0;
    lumi_usb_init(&usb);
    set(DIEPCTL(1), 0x80000000u);
    assert(lumi_usb_start(&usb, &env) == LUMI_KEYS_OK);
    assert(trace[0].kind == 'w' && trace[0].address == 0xE000E288u && trace[0].value == 0x2000);
    assert(trace[1].kind == 'b' && trace[1].address == 0xE000E44Du && trace[1].value == 0x20);
    assert(trace[2].kind == 'w' && trace[2].address == 0xE000E108u && trace[2].value == 0x2000);
    assert(get(DIEPCTL(1)) == 0x48000000u && get(DIEPCTL(2)) == 0);
    assert(seen('w', CORE + GRSTCTL, 0x80000001u) == 1 && seen('w', CORE + GRSTCTL, 0x420u) == 1);
    /* No AHB idle: 200,000 polls, no soft reset. */
    registers = traced = grstctl_reads = 0;
    idle = 0;
    lumi_usb_init(&usb);
    assert(lumi_usb_start(&usb, &env) == LUMI_KEYS_OK);
    assert(grstctl_reads == 200000u + 2);
    idle = 1;
}

static void test_descriptors(void)
{
    unsigned int k;

    boot();
    /* Device, wLength 0x40: 0x12 bytes, as 5 words, so 2 of string 0's. */
    assert(request(0x01000680u, 0x00400000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80012u) == 1);
    for (k = 0; k < 5; ++k)
        assert(seen('w', CORE + FIFO(0) + 4 * k, load32(lumi_usb_flash + 0x122 + 4 * k)) == 1);
    assert(seen('w', CORE + FIFO(0) + 20, ~0u) == 0);
    assert(usb.ep0_data == 0x08030A8Cu + 20 && usb.ep0_left == (uint16_t)(0x12 - 0x40));
    /* The count below 0: SETUP taken again. */
    assert(transfer_done(0) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DOEPTSIZ(0), 0x2000000u) == 1 && seen('w', CORE + DIEPTSIZ(0), ~0u) == 0);
    /* Configuration, wLength 0xFF: 0x52 bytes; the second packet's last word
     * reads the count after the descriptor. */
    assert(request(0x02000680u, 0x00FF0000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80040u) == 1 && usb.ep0_left == 0x12);
    assert(transfer_done(0) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80012u) == 1);
    assert(seen('w', CORE + FIFO(0) + 0x10, 0x00120201u) == 1);
    /* String 2 (bLength 0x21), wLength 0x8021: the low byte, 0x21. */
    assert(request(0x03020680u, 0x80210409u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80021u) == 1 && usb.ep0_data == 0x0803097Eu + 0x24);
    /* wLength 0x8000: a zero-length packet. */
    assert(request(0x01000680u, 0x80000000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DIEPTSIZ(0), 0x80000u) == 1 && usb.ep0_left == (uint16_t)-0x40);
    /* wLength 0x80FF: the second packet would read past the blob. */
    assert(request(0x01000680u, 0x80FF0000u) == LUMI_KEYS_OK);
    assert(usb.ep0_left == 0xBF);
    assert(transfer_done(0) == LUMI_KEYS_UNSUPPORTED);
    /* String 4: stall on EP0 OUT. */
    assert(request(0x03040680u, 0x00FF0000u) == LUMI_KEYS_OK);
    assert((get(DOEPCTL(0)) & 0x200000u) != 0 && seen('w', CORE + DIEPTSIZ(0), ~0u) == 0);
    assert(get(DOEPTSIZ(0)) == 0x60080018u);
}

static void test_requests(void)
{
    boot();
    /* GET_STATUS: a zero-length data stage. */
    assert(request(0x00000080u, 0x00020000u) == LUMI_KEYS_OK);
    assert(get(DIEPTSIZ(0)) == 0x80000u && usb.in[0].length == 0 && usb.in[0].is_in == 1);
    assert(seen('w', CORE + DIEPEMPMSK, ~0u) == 0 && (get(DIEPCTL(0)) & 0x84000000u) == 0x84000000u);
    /* SET_FEATURE and CLEAR_FEATURE on endpoint 0x82: the halt byte only. */
    assert(request(0x00000302u, 0x00000082u) == LUMI_KEYS_OK);
    assert(usb.halt == 4 && seen('w', CORE + DIEPTSIZ(0), 0x80000u) == 1);
    assert(request(0x00000102u, 0x00000002u) == LUMI_KEYS_OK);
    assert(usb.halt == 0);
    assert(request(0x00000302u, 0x00000003u) == LUMI_KEYS_OK);
    assert(usb.halt == 0 && seen('w', CORE + DIEPTSIZ(0), ~0u) == 0);
    /* SET_ADDRESS ORs, and only while unconfigured. */
    assert(request(0x00050500u, 0) == LUMI_KEYS_OK);
    assert((get(DCFG) & 0x7F0u) == 0x50u);
    assert(request(0x00010900u, 0) == LUMI_KEYS_OK);
    assert(usb.configured == 1);
    assert(request(0x00060500u, 0) == LUMI_KEYS_OK);
    assert((get(DCFG) & 0x7F0u) == 0x50u && seen('w', CORE + DOEPCTL(0), ~0u) == 2);
    /* SET_INTERFACE below 2 only. */
    assert(request(0x00010B01u, 0) == LUMI_KEYS_OK);
    assert(usb.alternate == 1);
    assert(request(0x00020B01u, 0) == LUMI_KEYS_OK);
    assert(usb.alternate == 1 && seen('w', CORE + DIEPTSIZ(0), ~0u) == 0);
    /* Unknown requests stall; EPENA clear, EPDIS is cleared first. */
    assert(request(0x00000700u, 0) == LUMI_KEYS_OK);
    assert(seen('w', CORE + DOEPCTL(0), ~0u) == 2);
}

static void test_data(void)
{
    static const uint8_t usb_on[12] = {0x04, 0xF0, 0x00, 0x21, 0x04, 0x10, 0x51, 0x01, 0x05, 0xF7, 0x00, 0x00};
    uint8_t bytes[12];
    unsigned int i;

    boot();
    assert(request(0x00010900u, 0) == LUMI_KEYS_OK);
    assert(get(DIEPCTL(2)) == 0x10888040u && (get(DAINTMSK) & 0x30005u) == 0x10005u);
    /* OUT 1: 6 bytes, of which one word reaches ring 0. */
    receive_status(1u | 6u << 4 | 2u << 17);
    receive_word(0x44332211u);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[0]) == 4 && usb.buffers[0][0] == 0x11 && usb.buffers[0][3] == 0x44);
    /* Phase B: the host input read, OUT 1 armed; SOF age counted. */
    usb.age = 0;
    connected = 0;
    for (i = 0; i < 6; ++i)
        lumi_queue_append(&usb.rings[1], (const uint8_t[]){(uint8_t)(0xA0 + i)}, 1);
    traced = 0;
    assert(lumi_usb_service(&usb, &env) == LUMI_KEYS_OK);
    assert(inputs == 1 && input_ring == &usb.rings[0] && usb.age == 1 && word == 1);
    assert(get(DOEPTSIZ(1)) == 0x00200100u && (get(DAINTMSK) & 0x20000u) != 0);
    /* IN 2: 6 bytes pending; the state change goes to the Nordic. */
    assert(usb.pending[1] == 6 && get(DIEPTSIZ(2)) == (6u | 1u << 19) && (get(DIEPEMPMSK) & 4) != 0);
    assert(usb.notified == 1 && usb.state == 1 && seen('r', CORE + DIEPCTL(2), ~0u) == 5);
    assert(lumi_queue_used(&nordic) == 12);
    lumi_queue_read(&nordic, bytes, 12);
    assert(memcmp(bytes, usb_on, 12) == 0);
    /* TXFE: one whole word only; the other 2 bytes stay. */
    set(DAINT, 4);
    set(DIEPINT(2), 0x80u);
    assert(irq(0x40000u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + FIFO(2), 0xA3A2A1A0u) == 1 && seen('w', CORE + FIFO(2), ~0u) == 1);
    assert(usb.scratch == 0xA3A2A1A0u && lumi_queue_used(&usb.rings[1]) == 2);
    assert(usb.pending[1] == (uint16_t)(6 - 0x40));
    /* XFRC: 8 bytes the FIFO still holds go back to the ring, then a flush. */
    set(DTXFSTS(2), 0x3E);
    assert(transfer_done(2) == LUMI_KEYS_OK);
    assert(lumi_queue_used(&usb.rings[1]) == 10 && seen('w', CORE + GRSTCTL, 0xA0u) == 1);
    assert(usb.pending[1] == 0xFFFFu);
    /* No room for 0x1FF words: an RX flush. */
    for (i = 0; i < 0x1FD; ++i)
        lumi_queue_append(&usb.rings[0], bytes, 1);
    receive_status(1u | 0x7FFu << 4 | 2u << 17);
    assert(irq(0x10u) == LUMI_KEYS_OK);
    assert(seen('w', CORE + GRSTCTL, 0x10u) == 1 && lumi_queue_used(&usb.rings[0]) == 0x201);
}

static void test_events(void)
{
    static const uint32_t speeds[4][3] = {
        /* DSTS, its reads, DIEPCTL0's low bits */
        {0, 2, 0}, {2, 3, 0}, {4, 5, 3}, {6, 4, 0}};
    unsigned int i;

    for (i = 0; i < 4; ++i) {
        boot();
        set(DIEPCTL(0), 0x7FFu);
        set(DSTS, speeds[i][0]);
        assert(irq(0x2000u) == LUMI_KEYS_OK);
        assert(seen('r', CORE + DSTS, ~0u) == speeds[i][1] && (get(DIEPCTL(0)) & 0x7FFu) == speeds[i][2]);
    }
    /* SOF, OTGINT. */
    boot();
    usb.age = 7;
    set(0x004u, 4);
    assert(irq(0x0000000Cu) == LUMI_KEYS_OK);
    assert(usb.age == 0 && seen('r', CORE + 0x004u, ~0u) == 2 && seen('w', CORE + 0x004u, 4) == 1);
    assert(seen('w', CORE + GINTSTS, 0xCu) == 1);
    /* Past stock's tables and records. */
    receive_status(3u | 4u << 4 | 2u << 17);
    assert(irq(0x10u) == LUMI_KEYS_UNSUPPORTED);
    receive_status(4u | 8u << 4 | 6u << 17);
    receive_word(0);
    receive_word(0);
    assert(irq(0x10u) == LUMI_KEYS_UNSUPPORTED);
    set(DAINTMSK, 0xFFFFFFFFu);
    set(DAINT, 1u << 13);
    assert(irq(0x40000u) == LUMI_KEYS_UNSUPPORTED);
    set(DAINT, 1u << 12);
    assert(irq(0x40000u) == LUMI_KEYS_OK);
}

static void test_null(void)
{
    lumi_usb_env broken = env;
    uint8_t active = 9;

    boot();
    assert(lumi_usb_start(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_usb_irq(&usb, NULL) == LUMI_KEYS_INVALID);
    broken.nordic = NULL;
    assert(lumi_usb_service(&usb, &broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.base = NULL;
    assert(lumi_usb_irq(&usb, &broken) == LUMI_KEYS_INVALID);
    assert(lumi_usb_active(&usb, NULL, &active) == LUMI_KEYS_INVALID && active == 9);
    usb.age = 9;
    set(DIEPCTL(2), 0x8000u);
    assert(lumi_usb_active(&usb, &bus, &active) == LUMI_KEYS_OK && active == 1);
    usb.age = 10;
    assert(lumi_usb_active(&usb, &bus, &active) == LUMI_KEYS_OK && active == 0);
}

int main(void)
{
    test_init();
    test_start();
    test_descriptors();
    test_requests();
    test_data();
    test_events();
    test_null();
    puts("lumi_usb: ok");
    return 0;
}
