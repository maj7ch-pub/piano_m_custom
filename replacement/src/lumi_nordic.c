#include "lumi_checks.h"
#include "lumi_fix.h"
#include "lumi_nordic.h"
#ifdef LUMI_DEVICE
#include "lumi_application_state.h"
#endif

#include <stddef.h>

#define SPI1 0x40013000u
#define SPI2 0x40003800u
#define GPIOB 0x40020400u
#define GPIOC 0x40020800u
#define GPIOD 0x40020C00u
#define SYSCFG_EXTICR 0x40013808u
#define EXTI_IMR 0x40013C00u
#define EXTI_RTSR 0x40013C08u
#define EXTI_FTSR 0x40013C0Cu
#define EXTI_PR 0x40013C14u
#define NVIC_ISER 0xE000E100u
#define NVIC_ICPR 0xE000E280u
#define NVIC_IPR 0xE000E400u
#define STREAM0 0x40026410u
#define STREAM2 0x40026440u
#define STREAM3 0x40026458u
#define STREAM5 0x40026488u

#define CR1 0x00u
#define CR2 0x04u
#define SR 0x08u
#define DR 0x0Cu
#define IDR 0x10u
#define LIFCR 0x08u
#define HIFCR 0x0Cu
#define SCR 0x00u
#define SNDTR 0x04u
#define SPAR 0x08u
#define SM0AR 0x0Cu
#define SM1AR 0x10u
#define SFCR 0x14u

#define CR1_SPE 0x40u
#define CR1_SSI 0x100u
#define SR_OVR 0x40u
#define SR_BSY 0x80u

const uint8_t lumi_nordic_irqs[LUMI_NORDIC_IRQS_SIZE] = {6, 7, 8, 9, 10, 23, 23, 23, 23, 23};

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

static int usable(const lumi_nordic *nordic, const lumi_nordic_env *env)
{
    return nordic != NULL && env != NULL && env->bus != NULL && env->bus->read != NULL &&
           env->bus->write != NULL && env->bus->write_byte != NULL;
}

static uint32_t get(const lumi_nordic_env *env, uint32_t address)
{
    return LUMI_REG_READ(env->bus, address);
}

static void put(const lumi_nordic_env *env, uint32_t address, uint32_t value)
{
    LUMI_REG_WRITE(env->bus, address, value);
}

static void set(const lumi_nordic_env *env, uint32_t address, uint32_t bits)
{
    put(env, address, get(env, address) | bits);
}

static void clear(const lumi_nordic_env *env, uint32_t address, uint32_t bits)
{
    put(env, address, get(env, address) & ~bits);
}

/* A shift by register: 0 from 32 on. */
static uint32_t bit(uint32_t n)
{
    return n < 32 ? 1u << n : 0;
}

void lumi_nordic_init(lumi_nordic *nordic)
{
    unsigned int i;
    uint8_t *b;

    if (nordic == NULL)
        return;
    b = nordic->block;
    for (i = 0; i < LUMI_NORDIC_BLOCK_SIZE; ++i)
        b[i] = 0;
    store32(b + LUMI_NORDIC_SPI, SPI1);
    store32(b + LUMI_NORDIC_OUTPUT, LUMI_NORDIC_RINGS);
    store32(b + LUMI_NORDIC_INPUT, LUMI_NORDIC_RINGS + 12u);
    store32(b + LUMI_NORDIC_CALLBACK, 0x08029061u);
    store32(b + LUMI_NORDIC_DMA, 0x40026400u);
    b[LUMI_NORDIC_CHANNEL] = 3;
    store32(b + LUMI_NORDIC_TX, STREAM3);
    store32(b + LUMI_NORDIC_RX, STREAM0);
    b[LUMI_NORDIC_UNIT] = 4;
    b[LUMI_NORDIC_FILLER] = 0xFF;
    store32(b + LUMI_NORDIC_PORT, GPIOB);
    b[LUMI_NORDIC_PIN] = 12;
    for (i = 0; i < 2; ++i) {
        nordic->rings[i].buffer = NULL;
        nordic->rings[i].size = 0;
        nordic->rings[i].read = 0;
        nordic->rings[i].write = 0;
    }
    for (i = 0; i < 2 * LUMI_NORDIC_RING; ++i)
        nordic->buffers[i / LUMI_NORDIC_RING][i % LUMI_NORDIC_RING] = 0;
}

int lumi_nordic_start(lumi_nordic *nordic, const lumi_nordic_env *env)
{
    uint8_t *b;
    uint32_t spi, tx, rx, port, pin, c, w, s, q, i;

    if (!usable(nordic, env))
        return LUMI_KEYS_INVALID;
    b = nordic->block;
    lumi_queue_init(&nordic->rings[0], nordic->buffers[0], LUMI_NORDIC_RING);
    lumi_queue_init(&nordic->rings[1], nordic->buffers[1], LUMI_NORDIC_RING);
    for (i = 0; i < LUMI_NORDIC_TRANSFER; ++i) {
        b[LUMI_NORDIC_RX_BUFFER + i] = b[LUMI_NORDIC_FILLER];
        b[LUMI_NORDIC_SPARE + i] = b[LUMI_NORDIC_FILLER];
    }

    port = load32(b + LUMI_NORDIC_PORT);
    pin = b[LUMI_NORDIC_PIN];
    c = port == GPIOC ? 2 : port == GPIOD ? 3 : port == GPIOB;
    w = SYSCFG_EXTICR + (pin & 0xFCu);
    s = (pin & 3u) * 4u;
    clear(env, w, 0xFu << s);
    set(env, w, c << s);
    set(env, EXTI_IMR, bit(pin));
    set(env, EXTI_RTSR, bit(pin));
    set(env, EXTI_FTSR, bit(pin));
    q = pin <= 9 ? lumi_nordic_irqs[pin] : 40u; /* never negative */
    put(env, NVIC_ICPR + (q >> 5) * 4u, 1u << (q & 31u));
    env->bus->write_byte(env->bus->context, NVIC_IPR + q, 0x10);
    put(env, NVIC_ISER + (q >> 5) * 4u, 1u << (q & 31u));

    spi = load32(b + LUMI_NORDIC_SPI);
    put(env, spi + CR1, 0x301);
    put(env, spi + CR2, 3);
    while (get(env, spi + SR) & SR_BSY)
        (void)get(env, spi + DR);

    tx = load32(b + LUMI_NORDIC_TX);
    rx = load32(b + LUMI_NORDIC_RX);
    put(env, tx + SCR, 0x01800400u | (uint32_t)b[LUMI_NORDIC_CHANNEL] << 25);
    put(env, rx + SCR, 0x01800400u | (uint32_t)b[LUMI_NORDIC_CHANNEL] << 25);
    put(env, rx + SFCR, 7);
    put(env, tx + SFCR, 7);
    put(env, rx + SPAR, spi + DR);
    put(env, tx + SPAR, spi + DR);
    put(env, tx + SM0AR, env->address + LUMI_NORDIC_TX_BUFFER);
    put(env, tx + SNDTR, LUMI_NORDIC_TRANSFER);
    set(env, tx + SCR, 0x30040u);
    put(env, rx + SM0AR, env->address + LUMI_NORDIC_RX_BUFFER);
    put(env, rx + SM1AR, env->address + LUMI_NORDIC_SPARE);
    put(env, rx + SNDTR, LUMI_NORDIC_TRANSFER);
    set(env, rx + SCR, 1);
    set(env, tx + SCR, 1);
    while (get(env, spi + SR) & SR_OVR)
        (void)get(env, spi + DR);
    while ((get(env, port + IDR) & bit(pin)) == 0)
        continue;
    set(env, spi + CR1, CR1_SPE);
    b[LUMI_NORDIC_ENABLED] = 1;
    return LUMI_KEYS_OK;
}

#ifndef LUMI_DEVICE
static int ready(const lumi_nordic *nordic, const lumi_nordic_env *env)
{
    return usable(nordic, env) && (nordic->block[LUMI_NORDIC_ENABLED] == 0 ||
                                   (nordic->rings[0].buffer != NULL && nordic->rings[1].buffer != NULL));
}
#endif

/* Stock 0x080294E8. */
static void rearm(lumi_nordic *nordic, const lumi_nordic_env *env)
{
    uint8_t *b = nordic->block;
    uint32_t spi = load32(b + LUMI_NORDIC_SPI), tx = load32(b + LUMI_NORDIC_TX), rx = load32(b + LUMI_NORDIC_RX);
    uint32_t dma = load32(b + LUMI_NORDIC_DMA), n, i;
    uint8_t filler;

    if (spi == SPI1) {
        if (tx == STREAM3)
            set(env, dma + LIFCR, 0x0F400000u);
        else if (tx == STREAM5)
            set(env, dma + HIFCR, 0xF40u);
        if (rx == STREAM0)
            set(env, dma + LIFCR, 0x3Du);
        else if (rx == STREAM2)
            set(env, dma + LIFCR, 0x3D0000u);
    }
    if (spi == SPI2) {
        set(env, dma + LIFCR, 0x0F400000u);
        set(env, dma + HIFCR, 0x3Du);
    }
    if (b[LUMI_NORDIC_ENABLED] == 0)
        return;
    clear(env, spi + CR2, 2);
    clear(env, spi + CR2, 1);
    clear(env, tx + SCR, 1);
    clear(env, rx + SCR, 1);

    filler = b[LUMI_NORDIC_FILLER];
    if (b[LUMI_NORDIC_RX_BUFFER] != filler) {
        for (n = 1; n < LUMI_NORDIC_TRANSFER && b[LUMI_NORDIC_RX_BUFFER + n] != filler; ++n)
            continue;
        /* N15: a transfer the ring has no room for is dropped. */
        if (!LUMI_FIX_N15 || lumi_queue_room(&nordic->rings[1], n))
            lumi_queue_append(&nordic->rings[1], b + LUMI_NORDIC_RX_BUFFER, n);
    }
    /* N14: the next transfer finds the filler after its last byte. */
    if (LUMI_FIX_N14)
        for (i = 0; i < LUMI_NORDIC_TRANSFER; ++i)
            b[LUMI_NORDIC_RX_BUFFER + i] = filler;
    n = lumi_queue_used(&nordic->rings[0]);
    n = n < b[LUMI_NORDIC_UNIT] ? 0 : (n < LUMI_NORDIC_TRANSFER ? n : LUMI_NORDIC_TRANSFER) & ~3u;
    if (n != 0)
        lumi_queue_read(&nordic->rings[0], b + LUMI_NORDIC_TX_BUFFER, n);
    for (i = n; i < LUMI_NORDIC_TRANSFER; ++i)
        b[LUMI_NORDIC_TX_BUFFER + i] = b[LUMI_NORDIC_FILLER];

    while (get(env, spi + SR) & SR_OVR)
        (void)get(env, spi + DR);
    put(env, rx + SNDTR, LUMI_NORDIC_TRANSFER);
    put(env, tx + SNDTR, LUMI_NORDIC_TRANSFER);
    set(env, rx + SCR, 1);
    set(env, tx + SCR, 1);
    set(env, spi + CR2, 1);
    set(env, spi + CR2, 2);
}

/* Stock 0x08029664, from the pending word's clearing on: pending is the
 * pin's bit. */
__attribute__((always_inline)) static inline void select_edge(lumi_nordic *nordic, const lumi_nordic_env *env,
                                                              uint32_t pending)
{
    uint32_t high, spi, cr1;

    put(env, EXTI_PR, pending);
    high = get(env, load32(nordic->block + LUMI_NORDIC_PORT) + IDR) & pending;
    spi = load32(nordic->block + LUMI_NORDIC_SPI);
    cr1 = get(env, spi + CR1);
    if (high == 0) {
        put(env, spi + CR1, cr1 & ~CR1_SSI);
        return;
    }
    put(env, spi + CR1, cr1 | CR1_SSI);
    rearm(nordic, env);
}

/* The same for any pin, the pending word read. */
__attribute__((noinline)) static void select_pending(lumi_nordic *nordic, const lumi_nordic_env *env, uint32_t pending)
{
    if (pending == bit(nordic->block[LUMI_NORDIC_PIN]))
        select_edge(nordic, env, pending);
}

int lumi_nordic_select(lumi_nordic *nordic, const lumi_nordic_env *env)
{
    LUMI_REQUIRE(ready(nordic, env), LUMI_KEYS_INVALID);
    select_pending(nordic, env, get(env, EXTI_PR));
    return LUMI_KEYS_OK;
}

#ifdef LUMI_DEVICE
/* The device's select interrupt (vector 56) is the edge's code itself, on the
 * one static block (lumi_application.c has it for every other build). The
 * Nordic's first clock edge follows the select line's fall within a
 * microsecond, and the slave counts no edge before SSI is cleared: the
 * pending word is read first, nothing is saved or called before it, and the
 * pin stock's block names (12) is tested as a constant. */
void lumi_link_select_interrupt(void)
{
    lumi_nordic *nordic = &lumi_state_nordic;
    uint32_t pending = get(&lumi_state_nordic_env, EXTI_PR);

    if (__builtin_expect(nordic->block[LUMI_NORDIC_PIN] == 12 && pending == 1u << 12, 1))
        select_edge(nordic, &lumi_state_nordic_env, pending);
    else
        select_pending(nordic, &lumi_state_nordic_env, pending);
}
#endif

int lumi_nordic_dma(lumi_nordic *nordic, const lumi_nordic_env *env)
{
    LUMI_REQUIRE(ready(nordic, env), LUMI_KEYS_INVALID);
    rearm(nordic, env);
    return LUMI_KEYS_OK;
}
