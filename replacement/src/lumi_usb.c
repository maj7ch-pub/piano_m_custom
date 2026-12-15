#include "lumi_checks.h"
#include "lumi_diag.h"
#include "lumi_fix.h"
#include "lumi_usb.h"
#ifdef LUMI_DEVICE
#include "lumi_application_state.h"
#endif

#include <stddef.h>

/* Stock reaches the core through the pointer 0x20010474 (env->base) and as
 * the literal 0x40040000 (CORE); each access below uses the one stock uses. */
#define CORE LUMI_USB_BASE

#define GOTGCTL 0x000u
#define GOTGINT 0x004u
#define GUSBCFG 0x00Cu
#define GRSTCTL 0x010u
#define GINTSTS 0x014u
#define GINTMSK 0x018u
#define GRXSTSP 0x020u
#define GRXFSIZ 0x024u
#define HNPTXFSIZ 0x028u
#define GCCFG 0x038u
#define DIEPTXF1 0x104u
#define DIEPTXF2 0x108u
#define DCFG 0x800u
#define DCTL 0x804u
#define DSTS 0x808u
#define DIEPMSK 0x810u
#define DOEPMSK 0x814u
#define DAINT 0x818u
#define DAINTMSK 0x81Cu
#define DIEPEMPMSK 0x834u
#define DEACHINTMSK 0x83Cu
#define DIEPCTL(n) (0x900u + 0x20u * (n))
#define DIEPINT(n) (0x908u + 0x20u * (n))
#define DIEPTSIZ(n) (0x910u + 0x20u * (n))
#define DTXFSTS(n) (0x918u + 0x20u * (n))
#define DOEPCTL(n) (0xB00u + 0x20u * (n))
#define DOEPINT(n) (0xB08u + 0x20u * (n))
#define DOEPTSIZ(n) (0xB10u + 0x20u * (n))
#define PCGCCTL 0xE00u
#define FIFO 0x1000u

/* Stock's tables, 0x18 bytes per endpoint: xEPINT, DTXFSTS, xEPTSIZ, xEPCTL,
 * FIFO and is_in. The OUT entries carry the IN DTXFSTS and FIFO 0. */
#define IN_TABLE 0x080309A0u   /* IN 0..3 */
#define OUT_TABLE 0x08030A00u  /* OUT 0..3 */
#define DATA_TABLE 0x08030AA4u /* OUT 1 and IN 2 */
#define ENTRY(table, index, offset) ((table) + 0x18u * (index) + (offset))
#define DEVICE 0x08030A8Cu
#define CONFIGURATION 0x20000004u /* then ep0_left and pending */

#define W(x) (uint8_t)(x), (uint8_t)((x) >> 8), (uint8_t)((x) >> 16), (uint8_t)((x) >> 24)
#define U(c) (c), 0 /* UTF-16LE */
#define IN_EP(i) \
    W(CORE + DIEPINT(i)), W(CORE + DTXFSTS(i)), W(CORE + DIEPTSIZ(i)), W(CORE + DIEPCTL(i)), \
        W(CORE + FIFO + 0x1000u * (i)), W(1u)
#define OUT_EP(i) \
    W(CORE + DOEPINT(i)), W(CORE + DTXFSTS(i)), W(CORE + DOEPTSIZ(i)), W(CORE + DOEPCTL(i)), W(CORE + FIFO), W(0u)

const uint8_t lumi_usb_flash[LUMI_USB_FLASH_SIZE] = {
    /* 0x0803096A: string 1 */
    0x14, 0x03, U('R'), U('O'), U('L'), U('I'), U(' '), U('L'), U('t'), U('d'), U('.'),
    /* 0x0803097E: string 2; bLength leaves out the last character's high byte */
    0x21, 0x03, U('L'), U('U'), U('M'), U('I'), U(' '), U('K'), U('e'), U('y'), U('s'), U(' '), U('B'), U('L'),
    U('O'), U('C'), U('K'), U(' '),
    /* 0x080309A0 */
    IN_EP(0), IN_EP(1), IN_EP(2), IN_EP(3),
    /* 0x08030A00 */
    OUT_EP(0), OUT_EP(1), OUT_EP(2), OUT_EP(3),
    /* 0x08030A60: string 3, the same */
    0x2B, 0x03, U('R'), U('O'), U('L'), U('I'), U(' '), U('L'), U('U'), U('M'), U('I'), U(' '), U('K'), U('e'),
    U('y'), U('s'), U(' '), U('B'), U('L'), U('O'), U('C'), U('K'), U(' '),
    /* 0x08030A8C: the device: USB 1.1, EP0 64 bytes, VID 0x2AF4, PID 0x0E00 */
    0x12, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 0x40, 0xF4, 0x2A, 0x00, 0x0E, 0x00, 0x00, 0x01, 0x02, 0x00, 0x01,
    /* 0x08030A9E: string 0, English (US), then padding */
    0x04, 0x03, 0x09, 0x04, 0x00, 0x00,
    /* 0x08030AA4 */
    OUT_EP(1), IN_EP(2),
};

/* Stock 0x08030924: strings 0..3. */
static const uint32_t strings[4] = {0x08030A9Eu, 0x0803096Au, 0x0803097Eu, 0x08030A60u};

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static int in_flash(uint32_t address)
{
    return address - LUMI_USB_FLASH <= LUMI_USB_FLASH_SIZE - 4u;
}

static uint32_t flash_word(uint32_t address)
{
    return load32(lumi_usb_flash + (address - LUMI_USB_FLASH));
}

static int32_t s16(uint16_t value)
{
    return (value & 0x8000u) != 0 ? (int32_t)value - 0x10000 : (int32_t)value;
}

/* 1 << n as ARM shifts by a register. */
static uint32_t bit(uint32_t n)
{
    return n < 32 ? 1u << n : 0;
}

static int valid(const lumi_usb *usb, const lumi_usb_env *env)
{
    return usb != NULL && env != NULL && env->base != NULL && env->connected != NULL && env->word != NULL &&
           env->nordic != NULL && env->bus != NULL && env->hooks != NULL;
}

static uint32_t bus_read(const lumi_usb_env *env, uint32_t address)
{
    return LUMI_REG_READ(env->bus, address);
}

static void bus_write(const lumi_usb_env *env, uint32_t address, uint32_t value)
{
    LUMI_REG_WRITE(env->bus, address, value);
}

static void bus_or(const lumi_usb_env *env, uint32_t address, uint32_t bits)
{
    bus_write(env, address, bus_read(env, address) | bits);
}

static void bus_bic(const lumi_usb_env *env, uint32_t address, uint32_t bits)
{
    bus_write(env, address, bus_read(env, address) & ~bits);
}

/* A GINTSTS flag cleared. Stock reads the register again and writes back every
 * flag set by then, so one raised since the handler's own read is cleared
 * unhandled. LUMI_FIX_U4: the flag alone is written. */
__attribute__((always_inline)) static inline void clear(const lumi_usb_env *env, uint32_t flag)
{
    if (LUMI_FIX_U4)
        bus_write(env, CORE + GINTSTS, flag);
    else
        bus_or(env, CORE + GINTSTS, flag);
}

/* A FIFO flush, its busy bit polled at most 200,000 times. */
__attribute__((always_inline)) static inline void flush(const lumi_usb_env *env, uint32_t command, uint32_t busy)
{
    uint32_t grstctl = *env->base + GRSTCTL, count = 200001;

    bus_write(env, grstctl, command);
    while (--count != 0 && (bus_read(env, grstctl) & busy) != 0)
        ;
}

/* Stock 0x0802B438: TX FIFO n, 0x10 all. */
static void flush_tx(const lumi_usb_env *env, uint32_t n)
{
    flush(env, n << 6 | 0x20u, 0x20u);
}

/* Stock 0x0802B418. */
static void flush_rx(const lumi_usb_env *env)
{
    flush(env, 0x10u, 0x10u);
}

/* Stock 0x0802B3E4: EP0 OUT takes 3 SETUP packets. */
static void arm_setup(const lumi_usb_env *env)
{
    uint32_t size = *env->base + DOEPTSIZ(0);

    bus_write(env, size, 0);
    bus_or(env, size, 0x80000u);
    bus_or(env, size, 0x18u);
    bus_or(env, size, 0x60000000u);
}

/* Stock 0x0802C818: an endpoint's interrupts masked, the endpoint inactive. */
__attribute__((always_inline)) static inline void deactivate(const lumi_usb_env *env, uint8_t num, uint8_t is_in)
{
    uint32_t base = *env->base, mask = bit(num), each = bus_read(env, base + DEACHINTMSK);

    mask = is_in == 1 ? (uint16_t)mask : mask << 16;
    bus_write(env, base + DEACHINTMSK, each & ~mask);
    bus_bic(env, base + DAINTMSK, mask);
    bus_bic(env, base + (is_in == 1 ? 0x900u : 0xB00u) + ((uint32_t)num << 5), 0x8000u);
}

/* Stock 0x08021230: a zero-length packet on EP0 IN. */
static void zlp(const lumi_usb_env *env)
{
    bus_write(env, CORE + DIEPTSIZ(0), 0x80000u);
    bus_or(env, CORE + DIEPCTL(0), 0x84000000u);
}

/* Stock 0x0802124C: EP0 IN's reply of length bytes. Stock passes it a value
 * that never reaches the FIFO: the length is cut to the maximum packet, 0. */
static void reply(lumi_usb *usb, const lumi_usb_env *env, uint32_t length)
{
    lumi_usb_endpoint *ep = &usb->in[0];
    uint32_t size = *env->base + DIEPTSIZ(0), value;

    ep->count = 0;
    ep->num = 0;
    ep->is_in = 1;
    ep->length = length;
    bus_write(env, size, bus_read(env, size) >> 19 << 19);
    bus_bic(env, size, 0x1FF80000u);
    value = bus_read(env, size);
    if (length > ep->maxpacket)
        ep->length = ep->maxpacket;
    bus_write(env, size, value | 0x80000u);
    value = bus_read(env, size);
    bus_write(env, size, (ep->length & 0x7FFFFu) | value);
    if (ep->length != 0)
        bus_or(env, *env->base + DIEPEMPMSK, 1);
    bus_or(env, *env->base + DIEPCTL(0), 0x84000000u);
}

/* Stock 0x080224DC: a STALL on the endpoint EP0 OUT's record names, then
 * SETUP taken again. LUMI_FIX_U13: on EP0 IN too, where a refused request's
 * data or status stage is asked; the core ends both at the next SETUP. */
static void stall(const lumi_usb *usb, const lumi_usb_env *env)
{
    const lumi_usb_endpoint *ep = &usb->out[0];
    uint32_t control = *env->base + (ep->is_in == 1 ? 0x900u : 0xB00u) + ((uint32_t)ep->num << 5);

    if (LUMI_FIX_U13)
        bus_or(env, CORE + DIEPCTL(0), 0x200000u);
    if ((bus_read(env, control) & 0x80000000u) == 0)
        bus_bic(env, control, 0x40000000u);
    bus_or(env, control, 0x200000u);
    arm_setup(env);
}

/* A byte at one of stock's addresses the EP0 data pointer reaches. */
static int data_byte(const lumi_usb *usb, uint32_t address, uint8_t *byte)
{
    uint32_t i = address - CONFIGURATION;
    uint16_t count;

    if (address - LUMI_USB_FLASH < LUMI_USB_FLASH_SIZE) {
        *byte = lumi_usb_flash[address - LUMI_USB_FLASH];
        return LUMI_KEYS_OK;
    }
    if (i < LUMI_USB_CONFIGURATION) {
        *byte = usb->configuration[i];
        return LUMI_KEYS_OK;
    }
    if (i >= LUMI_USB_CONFIGURATION + 6u)
        return LUMI_KEYS_UNSUPPORTED;
    count = i < LUMI_USB_CONFIGURATION + 2u ? usb->ep0_left : usb->pending[(i - LUMI_USB_CONFIGURATION - 2u) / 2];
    *byte = (uint8_t)(count >> 8 * (i & 1));
    return LUMI_KEYS_OK;
}

/* The bytes at such an address in place, when all size of them are: in the
 * table, or in the state's first fields, which the device lays out as stock
 * does (the configuration, then ep0_left and pending as stored). */
static const uint8_t *data_span(const lumi_usb *usb, uint32_t address, uint32_t size)
{
    uint32_t i = address - CONFIGURATION, f = address - LUMI_USB_FLASH;

    if (f < LUMI_USB_FLASH_SIZE && size <= LUMI_USB_FLASH_SIZE - f)
        return lumi_usb_flash + f;
#ifdef LUMI_DEVICE
    _Static_assert(offsetof(lumi_usb, ep0_left) == LUMI_USB_CONFIGURATION &&
                       offsetof(lumi_usb, pending) == LUMI_USB_CONFIGURATION + 2u,
                   "stock's layout");
    if (i < LUMI_USB_CONFIGURATION + 6u && size <= LUMI_USB_CONFIGURATION + 6u - i)
        return (const uint8_t *)usb + i;
#else
    if (i < LUMI_USB_CONFIGURATION && size <= LUMI_USB_CONFIGURATION - i)
        return usb->configuration + i;
#endif
    return NULL;
}

/* A packet of n bytes on EP0 IN, as whole words from source. */
__attribute__((always_inline)) static inline void send(const lumi_usb_env *env, const uint8_t *source, uint32_t n)
{
    uint32_t i;

    bus_write(env, CORE + DIEPTSIZ(0), n | 0x80000u);
    bus_or(env, CORE + DIEPCTL(0), 0x84000000u);
    for (i = 0; i < n; i += 4)
        bus_write(env, CORE + FIFO + i, load32(source + i));
}

/* The same from an address whose bytes are not all in place: each is
 * fetched first. */
__attribute__((noinline)) static int send_bytes(const lumi_usb *usb, const lumi_usb_env *env, uint32_t n)
{
    uint8_t data[0x40];
    uint32_t i;
    int status;

    for (i = 0; i < (n + 3) / 4 * 4; ++i) {
        status = data_byte(usb, usb->ep0_data + i, &data[i]);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    send(env, data, n);
    return LUMI_KEYS_OK;
}

/* Stock 0x080212D4: EP0 IN's next packet, up to 64 bytes, as whole words
 * from the data pointer; *sent 0 when the count is below 0. */
__attribute__((always_inline)) static inline int packet(lumi_usb *usb, const lumi_usb_env *env, int *sent)
{
    const uint8_t *source;
    uint32_t n, size;
    int status;

    *sent = 0;
    if ((usb->ep0_left & 0x8000u) != 0)
        return LUMI_KEYS_OK;
    n = usb->ep0_left < 0x40u ? usb->ep0_left : 0x40u;
    size = (n + 3) / 4 * 4;
    source = data_span(usb, usb->ep0_data, size);
    if (source != NULL) {
        send(env, source, n);
    } else {
        status = send_bytes(usb, env, n);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    usb->ep0_data += size;
    usb->ep0_left = (uint16_t)(usb->ep0_left - 0x40u);
    *sent = 1;
    return LUMI_KEYS_OK;
}

/* LUMI_FIX_U8: GET_STATUS, GET_CONFIGURATION and GET_INTERFACE's value, for
 * which stock's reply sends a packet of no bytes. Sent as a descriptor's last
 * packet is, and no more of it than wLength; a descriptor the host left
 * unfinished ends here. Out of line and with the request read again, so that
 * the other requests' path keeps stock's cost. */
__attribute__((noinline)) static void answer(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t w0 = usb->setup[0], w1 = usb->setup[1];
    uint32_t code = w0 >> 8 & 0xFFu, n = code == 0 ? 2 : 1, length = w1 >> 16, value = 0;
    uint8_t data[4];

    if (code == 8)
        value = usb->configured;
    else if (code == 10)
        value = usb->alternate;
    else if ((w0 & 0xFFu) == 0x82u)
        value = usb->halt >> (w1 & 0xFu) & 1u;
    store32(data, value);
    send(env, data, length < n ? length : n);
    if ((usb->ep0_left & 0x8000u) == 0)
        usb->ep0_left = 0xFFFFu;
}

#ifdef LUMI_DEVICE
#define QUEUE_INIT lumi_queue_init_inline
#else
#define QUEUE_INIT lumi_queue_init
#endif

/* SET_CONFIGURATION 0 or 1: OUT 1 and IN 2 inactive, or active with both
 * rings emptied. */
static void configure(lumi_usb *usb, const lumi_usb_env *env, uint32_t value)
{
    uint32_t control;

    usb->configured = (uint8_t)value;
    zlp(env);
    if (value == 0) {
        bus_bic(env, CORE + DOEPCTL(1), 0x8000u);
        bus_bic(env, CORE + DIEPCTL(2), 0x8000u);
        return;
    }
    bus_or(env, CORE + DOEPCTL(1), 0x10088040u);
    bus_or(env, CORE + DAINTMSK, 0x10000u);
    bus_or(env, CORE + DOEPMSK, 1);
    control = bus_read(env, CORE + DIEPCTL(2));
    QUEUE_INIT(&usb->rings[0], usb->buffers[0], LUMI_USB_RING);
    bus_write(env, CORE + DIEPCTL(2), control | 0x10888040u);
    bus_or(env, CORE + DAINTMSK, 4);
    bus_or(env, CORE + DIEPMSK, 0x11u);
    QUEUE_INIT(&usb->rings[1], usb->buffers[1], LUMI_USB_RING);
    usb->pending[1] = 0xFFFFu;
}

/* GET_DESCRIPTOR: the device, the configuration or strings 0..3, counted as
 * the low byte of the shorter of wLength, as signed, and the descriptor.
 * LUMI_FIX_U9: wLength as unsigned, so never more than the descriptor. */
static int descriptor(lumi_usb *usb, const lumi_usb_env *env, uint32_t value, uint32_t length)
{
    uint32_t address, cap;
    int32_t n;
    int sent;

    if (value == 0x100u) {
        address = DEVICE;
        cap = 0x12;
    } else if (value == 0x200u) {
        address = CONFIGURATION;
        cap = LUMI_USB_CONFIGURATION;
    } else if (value - 0x300u <= 3) {
        address = strings[value - 0x300u];
        cap = lumi_usb_flash[address - LUMI_USB_FLASH];
    } else {
        stall(usb, env);
        return LUMI_KEYS_OK;
    }
    n = LUMI_FIX_U9 ? (int32_t)(uint16_t)length : s16((uint16_t)length);
    if (n > (int32_t)cap)
        n = (int32_t)cap;
    usb->ep0_data = address;
    usb->ep0_left = (uint8_t)n;
    return packet(usb, env, &sent);
}

/* The SETUP request (stock 0x080231FE on): w0 = bmRequestType | bRequest << 8
 * | wValue << 16, w1 = wIndex | wLength << 16. What it refuses stalls. */
static int request(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t w0 = usb->setup[0], w1 = usb->setup[1];
    uint32_t type = w0 & 0xFFu, code = w0 >> 8 & 0xFFu, value = w0 >> 16, index = w1 & 0xFFFFu, length = w1 >> 16;

    switch (code) {
    case 0: /* GET_STATUS */
        if (type == 0x80u || type == 0x81u || (type == 0x82u && (index & 0xFu) <= 2)) {
            if (LUMI_FIX_U8)
                answer(usb, env);
            else
                reply(usb, env, 2);
            return LUMI_KEYS_OK;
        }
        break;
    case 1: /* CLEAR_FEATURE */
    case 3: /* SET_FEATURE */
        if (type == 2 && value == 0 && (index & 0xFu) <= 2) {
            if (code == 1)
                usb->halt = (uint8_t)(usb->halt & ~(1u << (index & 0xFu)));
            else
                usb->halt = (uint8_t)(usb->halt | 1u << (index & 0xFu));
            zlp(env);
            return LUMI_KEYS_OK;
        }
        break;
    case 5: /* SET_ADDRESS, ORed in; LUMI_FIX_U12: in place of the address DCFG holds */
        if (index == 0 && length == 0 && usb->configured == 0) {
            if (LUMI_FIX_U12)
                bus_write(env, CORE + DCFG, (bus_read(env, CORE + DCFG) & ~0x7F0u) | (value & 0x7Fu) << 4);
            else
                bus_or(env, CORE + DCFG, (value & 0x7Fu) << 4);
            zlp(env);
            return LUMI_KEYS_OK;
        }
        break;
    case 6:
        return descriptor(usb, env, value, length);
    case 8:  /* GET_CONFIGURATION */
    case 10: /* GET_INTERFACE */
        if (LUMI_FIX_U8)
            answer(usb, env);
        else
            reply(usb, env, 1);
        return LUMI_KEYS_OK;
    case 9:
        if (w0 < 0x20000u) {
            configure(usb, env, value);
            return LUMI_KEYS_OK;
        }
        break;
    case 11: /* SET_INTERFACE */
        if (w0 < 0x20000u) {
            usb->alternate = (uint8_t)value;
            zlp(env);
            return LUMI_KEYS_OK;
        }
        break;
    default:
        break;
    }
    stall(usb, env);
    return LUMI_KEYS_OK;
}

/* LUMI_FIX_U7: OUT data whose byte count is no multiple of 4, which no host
 * that sends whole USB-MIDI events makes. Its whole words go to the ring, with
 * room for them; the tail's word is read too and dropped. */
__attribute__((noinline)) static void tail(const lumi_usb_env *env, lumi_queue *ring, uint32_t fifo, uint32_t count)
{
    uint8_t bytes[4];

    if (!lumi_queue_room(ring, count & ~3u)) {
        flush_rx(env);
        return;
    }
    for (; count > 3; count -= 4) {
        store32(bytes, bus_read(env, fifo));
        lumi_queue_append(ring, bytes, 4);
    }
    (void)bus_read(env, fifo);
}

/* RXFLVL: one receive FIFO entry. OUT data goes to ring ep - 1 a word at a
 * time, after a room test for its word count; SETUP data to setup_fifo.
 * LUMI_FIX_U7: the room test is for the bytes appended.
 * LUMI_FIX_U19: OUT data for an endpoint past the table is dropped as data
 * without room is, and a SETUP packet's is not counted. */
static int receive(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t status = bus_read(env, CORE + GRXSTSP), ep, count;
    uint32_t fifo, i;
    uint8_t bytes[4];
    lumi_queue *ring;

    bus_bic(env, CORE + GINTMSK, 0x10u);
#if defined(__arm__)
    /* No instruction: the status word's fields are taken after the write above. The compiler
     * puts two of them before it otherwise, and the write a cycle later than without the fix. */
    if (LUMI_FIX_U7)
        __asm__ volatile("" : "+r"(status));
#endif
    ep = status & 0xFu;
    count = status >> 4 & 0x7FFu;
    switch (status >> 17 & 0xFu) {
    case 2:
        if (ep == 0 || count == 0)
            break;
        if (ep > 2) { /* past stock's table */
            if (!LUMI_FIX_U19)
                return LUMI_KEYS_UNSUPPORTED;
            flush_rx(env);
            break;
        }
        fifo = flash_word(ENTRY(DATA_TABLE, ep - 1, 0x10));
        ring = &usb->rings[ep - 1];
        if (LUMI_FIX_U7) {
            if (__builtin_expect((count & 3u) != 0, 0)) {
                tail(env, ring, fifo, count);
                break;
            }
            if (!lumi_queue_room(ring, count)) {
                flush_rx(env);
                break;
            }
            do { /* whole words, at least one */
                store32(bytes, bus_read(env, fifo));
                lumi_queue_append(ring, bytes, 4);
            } while ((count -= 4) != 0);
            break;
        }
        if (!lumi_queue_room(ring, count >> 2)) {
            flush_rx(env);
            break;
        }
        for (i = 0; i < count >> 2; ++i) {
            store32(bytes, bus_read(env, fifo));
            lumi_queue_append(ring, bytes, 4);
        }
        break;
    case 6:
        usb->setup_fifo[0] = bus_read(env, *env->base + FIFO);
        usb->setup_fifo[1] = bus_read(env, *env->base + FIFO);
        if (ep > 3) { /* past stock's records */
            if (!LUMI_FIX_U19)
                return LUMI_KEYS_UNSUPPORTED;
            break;
        }
        usb->out[ep].count += count;
        break;
    default:
        break;
    }
    bus_or(env, CORE + GINTMSK, 0x10u);
    return LUMI_KEYS_OK;
}

/* USBRST. */
static void reset(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t i;

    usb->configured = 0;
    usb->halt = 0;
    bus_bic(env, CORE + DCTL, 1);
    flush_tx(env, 0x10);
    flush_rx(env);
#ifdef LUMI_DEVICE
    /* Straight-line code, each endpoint's table words as constants. */
#pragma clang loop unroll(full)
#endif
    for (i = 0; i < 4; ++i) {
        bus_write(env, flash_word(ENTRY(IN_TABLE, i, 0)), 0xFFu);
        bus_write(env, flash_word(ENTRY(OUT_TABLE, i, 0)), 0xFFu);
        deactivate(env, usb->in[i].num, usb->in[i].is_in);
        deactivate(env, usb->out[i].num, usb->out[i].is_in);
    }
    bus_write(env, CORE + DAINT, 0xFFFFFFFFu);
    bus_or(env, CORE + DAINTMSK, 0x10001u);
    bus_or(env, CORE + DOEPMSK, 0xBu);
    bus_or(env, CORE + DIEPMSK, 0xBu);
    bus_bic(env, CORE + DCFG, 0x7F0u);
    arm_setup(env);
    clear(env, 0x1000u);
}

/* ENUMDNE: EP0's maximum packet from the speed, with stock's tests, each a
 * fresh read of DSTS. */
static void enumerated(const lumi_usb_env *env)
{
    uint32_t base = *env->base;

    bus_bic(env, base + DIEPCTL(0), 0x7FFu);
    if ((bus_read(env, base + DSTS) & 6u) == 4)
        bus_or(env, base + DIEPCTL(0), 3);
    bus_or(env, base + DCTL, 0x100u);
    if ((bus_read(env, base + DSTS) & 6u) == 0 ||
        ((bus_read(env, base + DSTS) & 6u) != 2 && (bus_read(env, base + DSTS) & 6u) != 6 &&
         (bus_read(env, base + DSTS) & 6u) != 4))
        bus_bic(env, CORE + DIEPCTL(0), 0x7FFu);
    clear(env, 0x2000u);
}

/* IN 1 and IN 2 after a transfer: what the FIFO still holds goes back to
 * the ring. */
__attribute__((always_inline)) static inline int unsent(lumi_usb *usb, const lumi_usb_env *env, uint32_t ep)
{
    uint32_t free;

    if (ep > 2) /* past stock's table; LUMI_FIX_U19: nothing to put back */
        return LUMI_FIX_U19 ? LUMI_KEYS_OK : LUMI_KEYS_UNSUPPORTED;
    free = bus_read(env, flash_word(ENTRY(DATA_TABLE, ep - 1, 4)));
    if (free != 0x40u) {
        LUMI_DIAG_DROP(LUMI_DIAG_REWIND);
        lumi_queue_unread(&usb->rings[ep - 1], (uint16_t)((0x40u - free) * 4));
        flush_tx(env, ep);
    }
    usb->pending[ep - 1] = 0xFFFFu;
    return LUMI_KEYS_OK;
}

/* XFRC on IN endpoint ep: EP0's next packet, else SETUP taken again; IN 1
 * and IN 2 put back what their FIFO still holds. */
__attribute__((always_inline)) static inline int transfer_done(lumi_usb *usb, const lumi_usb_env *env, uint32_t ep, uint32_t intr)
{
    int status, sent;

    bus_bic(env, CORE + DIEPEMPMSK, 1u << ep);
    bus_write(env, intr, 1);
    if (ep == 0) {
        sent = 0;
        if ((usb->ep0_left & 0x8000u) == 0) { /* packet's own test, before its call */
            status = packet(usb, env, &sent);
            if (status != LUMI_KEYS_OK)
                return status;
        }
        if (!sent) {
            bus_write(env, CORE + DOEPTSIZ(0), 0x2000000u);
            bus_or(env, CORE + DOEPCTL(0), 0x84000000u);
        }
        return LUMI_KEYS_OK;
    }
    return unsent(usb, env, ep);
}

/* TXFE on IN endpoint ep: IN 1 and IN 2 send up to 64 bytes of their ring,
 * whole words only, or end the transfer when nothing is pending. */
__attribute__((always_inline)) static inline int fifo_empty(lumi_usb *usb, const lumi_usb_env *env, uint32_t ep)
{
    uint32_t control, fifo;
    int32_t left, n;
    uint8_t bytes[4];

    bus_bic(env, CORE + DIEPEMPMSK, 1u << ep);
    if (ep == 0)
        return LUMI_KEYS_OK;
    if (ep > 2) /* past stock's counts; LUMI_FIX_U19: only masked, above */
        return LUMI_FIX_U19 ? LUMI_KEYS_OK : LUMI_KEYS_UNSUPPORTED;
    left = s16(usb->pending[ep - 1]);
    control = flash_word(ENTRY(DATA_TABLE, ep - 1, 0xC));
    if (left > 0) {
        bus_or(env, control, 0x84000000u);
        fifo = flash_word(ENTRY(DATA_TABLE, ep - 1, 0x10));
        for (n = left < 0x40 ? left : 0x40; n > 3; n -= 4) {
            lumi_queue_read(&usb->rings[ep - 1], bytes, 4);
            usb->scratch = load32(bytes);
            bus_write(env, fifo, usb->scratch);
        }
        usb->pending[ep - 1] = (uint16_t)(usb->pending[ep - 1] - 0x40u);
        bus_or(env, CORE + DIEPEMPMSK, 1u << ep);
    } else if (left == 0) {
        bus_write(env, flash_word(ENTRY(DATA_TABLE, ep - 1, 8)), 0x80000u);
        bus_or(env, control, 0x84000000u);
        usb->pending[ep - 1] = 0xFFFFu;
    }
    return LUMI_KEYS_OK;
}

/* IEPINT: each IN endpoint with an interrupt, from 0 up. */
static int in_endpoints(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t base = *env->base, bits, ep, mask, empty, intr, status;
    int result;

    bits = bus_read(env, base + DAINT);
    bits = (bits & bus_read(env, base + DAINTMSK)) & 0xFFFFu;
    for (ep = 0; bits != 0; ++ep, bits >>= 1) {
        if ((bits & 1) == 0)
            continue;
        mask = bus_read(env, CORE + DIEPMSK);
        empty = bus_read(env, CORE + DIEPEMPMSK);
        if (LUMI_FIX_U19 && ep > 3) /* past the table: left alone */
            break;
        if (!LUMI_FIX_U19 && !in_flash(ENTRY(IN_TABLE, ep, 0)))
            return LUMI_KEYS_UNSUPPORTED;
        intr = flash_word(ENTRY(IN_TABLE, ep, 0));
        status = bus_read(env, intr) & (mask | (uint8_t)((empty >> ep) << 7));
        if ((status & 1) != 0) {
            result = transfer_done(usb, env, ep, intr);
            if (result != LUMI_KEYS_OK)
                return result;
        }
        if ((status & 2) != 0)
            bus_write(env, intr, 2);
        if ((status & 8) != 0)
            bus_write(env, intr, 8);
        if ((status & 0x10u) != 0)
            bus_write(env, intr, 0x10u);
        if ((status & 0x40u) != 0)
            bus_write(env, intr, 0x40u);
        if ((status & 0x80u) != 0) {
            result = fifo_empty(usb, env, ep);
            if (result != LUMI_KEYS_OK)
                return result;
        }
    }
    return LUMI_KEYS_OK;
}

/* OEPINT: each OUT endpoint with an interrupt, from 0 up; a SETUP packet's
 * request is handled here, on any endpoint. */
static int out_endpoints(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t base = *env->base, bits, ep, status, intr;
    int result;

    bits = bus_read(env, base + DAINT);
    bits = (bits & bus_read(env, base + DAINTMSK)) >> 16;
    for (ep = 0; bits != 0; ++ep, bits >>= 1) {
        if ((bits & 1) == 0)
            continue;
        status = bus_read(env, base + DOEPINT(ep));
        status &= bus_read(env, base + DOEPMSK);
        if ((status & 0xBu) == 0)
            continue;
        if (LUMI_FIX_U19 && ep > 3) /* past the table: left alone */
            break;
        if (!LUMI_FIX_U19 && !in_flash(ENTRY(OUT_TABLE, ep, 0)))
            return LUMI_KEYS_UNSUPPORTED;
        intr = flash_word(ENTRY(OUT_TABLE, ep, 0));
        if ((status & 1) != 0)
            bus_write(env, intr, 1);
        if ((status & 2) != 0)
            bus_write(env, intr, 2);
        if ((status & 8) != 0) {
            bus_write(env, intr, 8);
            usb->setup[0] = usb->setup_fifo[0];
            usb->setup[1] = usb->setup_fifo[1];
            result = request(usb, env);
            if (result != LUMI_KEYS_OK)
                return result;
        }
    }
    return LUMI_KEYS_OK;
}

static uint8_t usb_active(const lumi_usb *usb, const lumi_usb_bus *bus)
{
    return (uint8_t)((LUMI_REG_READ(bus, CORE + DIEPCTL(2)) & 0x8000u) != 0 && usb->age <= 9);
}

static void endpoint(lumi_usb_endpoint *ep, uint8_t num, uint8_t is_in)
{
    ep->num = num;
    ep->is_in = is_in;
    ep->type = 0;
    ep->tx_fifo = num;
    ep->maxpacket = 0;
    ep->buffer = 0;
    ep->length = 0;
}

/* An endpoint disabled when enabled, its size and interrupts cleared. */
static void stop(const lumi_usb_env *env, uint32_t control)
{
    bus_write(env, control, (bus_read(env, control) & 0x80000000u) != 0 ? 0x48000000u : 0);
    bus_write(env, control + 0x10u, 0);
    bus_write(env, control + 8u, 0xFFu);
}

void lumi_usb_init(lumi_usb *usb)
{
    /* Stock .data: wTotalLength 0 until lumi_usb_start. */
    static const uint8_t configuration[LUMI_USB_CONFIGURATION] = {
        0x09, 0x02, 0x00, 0x00, 0x02, 0x01, 0x00, 0x80, 0xFA, /* 2 interfaces, 500 mA */
        0x09, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x03, /* 0: audio control */
        0x09, 0x24, 0x01, 0x00, 0x01, 0x09, 0x00, 0x01, 0x01, /* its header: streaming interface 1 */
        0x09, 0x04, 0x01, 0x00, 0x02, 0x01, 0x03, 0x00, 0x03, /* 1: MIDI streaming */
        0x07, 0x24, 0x01, 0x00, 0x01, 0x2E, 0x00,             /* its header */
        0x06, 0x24, 0x02, 0x01, 0x01, 0x00,                   /* embedded IN jack 1 */
        0x09, 0x24, 0x03, 0x01, 0x02, 0x01, 0x01, 0x01, 0x00, /* embedded OUT jack 2, from jack 1 */
        0x07, 0x05, 0x01, 0x02, 0x40, 0x00, 0x01,             /* bulk OUT 1 */
        0x05, 0x25, 0x01, 0x01, 0x01,                         /* its jack 1 */
        0x07, 0x05, 0x82, 0x02, 0x40, 0x00, 0x01,             /* bulk IN 2 */
        0x05, 0x25, 0x01, 0x01, 0x02,                         /* its jack 2 */
    };
    uint32_t i;

    for (i = 0; i < LUMI_USB_CONFIGURATION; ++i)
        usb->configuration[i] = configuration[i];
    usb->ep0_left = 0xFFFFu;
    usb->pending[0] = usb->pending[1] = 0xFFFFu;
    usb->age = 10;
    usb->ep0_data = 0;
    usb->input_set = 0;
    usb->configured = 0;
    for (i = 0; i < 2; ++i)
        lumi_queue_init(&usb->rings[i], NULL, 0);
    for (i = 0; i < 2 * LUMI_USB_RING; ++i)
        usb->buffers[i / LUMI_USB_RING][i % LUMI_USB_RING] = 0;
    usb->halt = 0;
    usb->alternate = 0;
    usb->scratch = 0;
    for (i = 0; i < 4; ++i) {
        endpoint(&usb->in[i], 0, 0);
        endpoint(&usb->out[i], 0, 0);
        usb->in[i].count = usb->out[i].count = 0;
    }
    usb->setup[0] = usb->setup[1] = 0;
    usb->setup_fifo[0] = usb->setup_fifo[1] = 0;
    usb->state = 0;
    usb->notified = 0;
}

int lumi_usb_start(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t base, i, count, receive_size, size0, size1;

    if (!valid(usb, env))
        return LUMI_KEYS_INVALID;
    base = *env->base;
    usb->configuration[2] = LUMI_USB_CONFIGURATION;
    lumi_queue_init(&usb->rings[0], usb->buffers[0], LUMI_USB_RING);
    lumi_queue_init(&usb->rings[1], usb->buffers[1], LUMI_USB_RING);
    env->bus->write(env->bus->context, LUMI_USB_NVIC_ICPR2, 0x2000u);
    env->bus->write_byte(env->bus->context, LUMI_USB_NVIC_IPR77, 0x20);
    env->bus->write(env->bus->context, LUMI_USB_NVIC_ISER2, 0x2000u);
    /* The core's soft reset once the AHB is idle, skipped when it never is. */
    bus_or(env, base + GUSBCFG, 0x40u);
    count = 200001;
    while (--count != 0 && (bus_read(env, base + GRSTCTL) & 0x80000000u) == 0)
        ;
    if (count != 0) {
        bus_or(env, base + GRSTCTL, 1);
        count = 200001;
        while (--count != 0 && (bus_read(env, base + GRSTCTL) & 1) != 0)
            ;
    }
    bus_write(env, base + GCCFG, 0x10000u);
    bus_bic(env, base + GUSBCFG, 0x60000000u);
    bus_or(env, base + GUSBCFG, 0x40000000u);
    env->hooks->wait(env->hooks->context, 50);
    for (i = 0; i < 4; ++i) {
        endpoint(&usb->in[i], (uint8_t)i, 1);
        endpoint(&usb->out[i], (uint8_t)i, 0);
    }
    bus_or(env, base + GCCFG, 0x200000u);
    bus_bic(env, base + GCCFG, 0x200000u);
    bus_or(env, base + GOTGCTL, 0x40u);
    bus_or(env, base + GOTGCTL, 0x80u);
    bus_write(env, base + PCGCCTL, 0);
    bus_write(env, base + DCFG, bus_read(env, base + DCFG));
    bus_or(env, base + DCFG, 3);
    flush_tx(env, 0x10);
    flush_rx(env);
    bus_write(env, base + DIEPMSK, 0);
    bus_write(env, base + DOEPMSK, 0);
    bus_write(env, base + DAINT, 0xFFFFFFFFu);
    bus_write(env, base + DAINTMSK, 0);
    for (i = 0; i < 4; ++i)
        stop(env, base + DIEPCTL(i));
    for (i = 0; i < 4; ++i)
        stop(env, base + DOEPCTL(i));
    bus_bic(env, base + DIEPMSK, 0x100u);
    bus_write(env, base + GINTMSK, 0);
    bus_write(env, base + GINTSTS, 0xBFFFFFFFu);
    bus_or(env, base + GINTMSK, 0x10u);
    bus_or(env, base + GINTMSK, 0x803C3800u);
    /* TX FIFO 2 starts after the receive FIFO and TX FIFOs 0 and 1, which
     * keep their reset sizes. */
    bus_write(env, CORE + GRXFSIZ, 0x40u);
    receive_size = bus_read(env, CORE + GRXFSIZ);
    size0 = bus_read(env, CORE + HNPTXFSIZ);
    size1 = bus_read(env, CORE + DIEPTXF1);
    bus_write(env, CORE + DIEPTXF2, (uint16_t)((size0 >> 16) + (size1 >> 16) + receive_size) | 0x400000u);
    usb->input_set = 1;
    return LUMI_KEYS_OK;
}

__attribute__((always_inline)) static inline int irq(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t status, value;
    int result;

    /* Read once and tested raw; each flag's clear writes back all set flags
     * (LUMI_FIX_U4: the flag alone). */
    status = bus_read(env, CORE + GINTSTS);
    if ((status & 8u) != 0) { /* SOF */
        clear(env, 8u);
        usb->age = 0;
    }
    /* The frequent interrupt is a start of frame or an IN endpoint's alone:
     * the rarer flags are tested as two groups first, in stock's order. */
    if ((status & 0x3C10u) != 0) {
        if ((status & 0x10u) != 0) {
            result = receive(usb, env);
            if (result != LUMI_KEYS_OK)
                return result;
        }
        if ((status & 0x400u) != 0)
            clear(env, 0x400u);
        if ((status & 0x800u) != 0)
            clear(env, 0x800u);
        if ((status & 0x1000u) != 0)
            reset(usb, env);
        if ((status & 0x2000u) != 0)
            enumerated(env);
    }
    if ((status & 0x40000u) != 0) {
        result = in_endpoints(usb, env);
        if (result != LUMI_KEYS_OK)
            return result;
    }
    if ((status & 0x80000u) != 0) {
        result = out_endpoints(usb, env);
        if (result != LUMI_KEYS_OK)
            return result;
    }
    if ((status & 0xC0300006u) != 0) {
        if ((status & 0x80000000u) != 0) { /* WKUP */
            bus_bic(env, CORE + DCTL, 1);
            clear(env, 0x80000000u);
        }
        if ((status & 0x40000000u) != 0)
            clear(env, 0x40000000u);
        if ((status & 4u) != 0) { /* OTGINT */
            value = bus_read(env, CORE + GOTGINT);
            bus_or(env, CORE + GOTGINT, value);
        }
        if ((status & 2u) != 0)
            clear(env, 2u);
        if ((status & 0x100000u) != 0)
            clear(env, 0x100000u);
        if ((status & 0x200000u) != 0)
            clear(env, 0x200000u);
    }
    return LUMI_KEYS_OK;
}

int lumi_usb_irq(lumi_usb *usb, const lumi_usb_env *env)
{
    LUMI_REQUIRE(valid(usb, env), LUMI_KEYS_INVALID);
    return irq(usb, env);
}

#ifdef LUMI_DEVICE
/* The device's OTG_HS interrupt is the handler itself, on the one static
 * state (lumi_application.c has it for every other build). */
void lumi_usb_interrupt(void)
{
    int result = irq(&lumi_state_usb, &lumi_state_usb_env);

    if (__builtin_expect(result != LUMI_KEYS_OK, 0))
        lumi_application_stop(result);
}
#endif

int lumi_usb_service(lumi_usb *usb, const lumi_usb_env *env)
{
    uint32_t i, control, size;
    int32_t n;
    int result;

    LUMI_REQUIRE(valid(usb, env), LUMI_KEYS_INVALID);
    if (usb->age <= 9)
        usb->age = (uint8_t)(usb->age + 1);
    /* OUT 1 re-armed after the host input is read; IN 2 given up to 60 bytes. */
    for (i = 0; i < 2; ++i) {
        control = flash_word(ENTRY(DATA_TABLE, i, 0xC));
        size = flash_word(ENTRY(DATA_TABLE, i, 8));
        if ((bus_read(env, control) & 0x8000u) == 0 || lumi_queue_used(&usb->rings[i]) == 0)
            continue;
        if (flash_word(ENTRY(DATA_TABLE, i, 0x14)) == 0) {
            if (usb->input_set == 0)
                continue;
            result = env->hooks->input(env->hooks->context, &usb->rings[i]);
            if (result != LUMI_KEYS_OK)
                return result;
            bus_write(env, size, 0x00200100u);
            bus_or(env, control, 0x84000000u);
            bus_or(env, CORE + GINTMSK, 0x80000u);
            bus_or(env, CORE + DOEPMSK, 1);
            bus_or(env, CORE + DAINTMSK, 1u << (i + 17));
        } else {
            if (s16(usb->pending[i]) > 0)
                continue;
            n = s16(lumi_queue_used(&usb->rings[i]));
            if (n > 60)
                n = 60;
            usb->pending[i] = (uint16_t)n;
            bus_write(env, size, (uint32_t)n | (uint32_t)(uint8_t)(n / 64 + 1) << 19);
            bus_or(env, control, 0x84000000u);
            bus_or(env, CORE + DIEPEMPMSK, 1u << (i + 1));
        }
    }
    if (*env->connected == 0)
        *env->word = *env->word + 1;
    /* The Nordic hears of a change, with stock's three reads. */
    if (usb_active(usb, env->bus) != usb->notified) {
        uint8_t message[7] = {0xF0, 0x00, 0x21, 0x10, 0x51, 0x00, 0xF7};

        LUMI_DIAG_DROP(LUMI_DIAG_ACTIVE_CHANGE);
        message[5] = usb_active(usb, env->bus);
        lumi_queue_push_sysex(env->nordic, message, sizeof message);
        usb->notified = usb_active(usb, env->bus);
        usb->state = usb->notified;
    }
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
    lumi_diag_drops_report();
#endif
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
    lumi_diag_sched_report();
#endif
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
    lumi_diag_raw_report();
#endif
    return LUMI_KEYS_OK;
}

int lumi_usb_active(const lumi_usb *usb, const lumi_usb_bus *bus, uint8_t *active)
{
    if (usb == NULL || bus == NULL || active == NULL)
        return LUMI_KEYS_INVALID;
    *active = usb_active(usb, bus);
    return LUMI_KEYS_OK;
}
