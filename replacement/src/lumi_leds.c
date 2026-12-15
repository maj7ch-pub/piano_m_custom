#include "lumi_checks.h"
#include "lumi_leds.h"
#include "lumi_diag.h"
#include "lumi_fix.h"
#ifdef LUMI_DEVICE
#include "lumi_application_state.h"
#endif

#include <stddef.h>

#include "lumi_f32.h"

#define I2C_CR1 (LUMI_LEDS_I2C1 + 0x00u)
#define I2C_CR2 (LUMI_LEDS_I2C1 + 0x04u)
#define I2C_DR (LUMI_LEDS_I2C1 + 0x10u)
#define I2C_SR1 (LUMI_LEDS_I2C1 + 0x14u)
#define I2C_SR2 (LUMI_LEDS_I2C1 + 0x18u)
#define I2C_CCR (LUMI_LEDS_I2C1 + 0x1Cu)
#define I2C_TRISE (LUMI_LEDS_I2C1 + 0x20u)
#define DMA_HISR (LUMI_LEDS_DMA1 + 0x04u)
#define DMA_HIFCR (LUMI_LEDS_DMA1 + 0x0Cu)
#define S7CR (LUMI_LEDS_DMA1 + 0xB8u)
#define S7NDTR (LUMI_LEDS_DMA1 + 0xBCu)
#define S7PAR (LUMI_LEDS_DMA1 + 0xC0u)
#define S7M0AR (LUMI_LEDS_DMA1 + 0xC4u)

#define CR1_PE 0x001u
#define CR1_START 0x100u
#define CR1_STOP 0x200u
#define CR2_DMAEN 0x800u
#define SR1_SB 0x01u
#define SR1_ADDR 0x02u
#define SR1_TXE 0x80u
#define SR2_BUSY 0x02u
/* Stock polls 1000 times, 9 cycles a failed poll (0x0802143C, 0x0802146C): the time a chip has
 * to answer. The device's poll is 7 cycles, so it polls 1286 times for that time
 * (scripts/poll_window_check.py; docs/C93C_BRINGUP.md). */
#ifdef LUMI_DEVICE
#define POLLS 1286u
#else
#define POLLS 1000u
#endif

#define B LUMI_LEDS_DRIVERS /* step 0's driver */
#define C (LUMI_LEDS_DRIVERS + 4u) /* step 2's, may be 0 */
#define D (LUMI_LEDS_DRIVERS + 8u) /* step 1's */

const uint8_t lumi_leds_channels[LUMI_LEDS_CHANNELS_SIZE] = {
    /* 0x08030D4A: configurations 0 and 1, by key & 7 */
    4, 5, 6, 7, 0, 1, 2, 3,
    /* 0x08030D52: configurations 3 and 4, keys 0..11 */
    8, 9, 10, 11, 3, 7, 1, 6, 0, 2, 4, 5,
    /* 0x08030D5E: the same, the other keys by key % 12 */
    5, 7, 4, 10, 6, 8, 11, 9, 0, 1, 2, 3,
};
#define LOW 0u    /* configurations 0 and 1 */
#define FIRST 8u  /* 3 and 4, step 0 */
#define SECOND 20u /* 3 and 4, step 1 */

const uint32_t lumi_leds_points[LUMI_LEDS_POINT_COUNT] = {
    0x00000000u, 0x3BA0902Eu, 0x3BD4FDF4u, 0x3C1374BCu, 0x3C656042u, 0x3C9374BCu, 0x3CBC6A7Fu,
    0x3CFDF3B6u, 0x3D23D70Au, 0x3D6147AEu, 0x3D89374Cu, 0x3DCCCCCDu, 0x3E0A3D71u, 0x3E2E147Bu,
    0x3E6B851Fu, 0x3E970A3Du, 0x3EC28F5Cu, 0x3EF013A9u, 0x3F19999Au, 0x3F4CCCCDu, 0x3F800000u,
};

/* The driver objects the constructor builds in the block, with the vtable
 * each one's first word holds. Object size names the class family: 0x28 (8
 * channel groups of a 24-channel chip), 0x68 (24 channels, gaps between
 * groups), 0x74 (36 channels), 0x50 (36 channels, a curved second bank). */
typedef struct {
    uint32_t vtable;
    uint16_t offset;
    uint8_t size, chip;
} driver_object;

static const driver_object objects[10] = {
    {0x08033450u, 0x004, 0x28, 0x28}, {0x08033494u, 0x02C, 0x28, 0x2A}, {0x080334D8u, 0x054, 0x28, 0x2B},
    {0x080335D8u, 0x07C, 0x68, 0x34}, {0x0803361Cu, 0x0E4, 0x68, 0x35}, {0x08033660u, 0x14C, 0x68, 0x37},
    {0x08033550u, 0x1B4, 0x74, 0x34}, {0x08033594u, 0x228, 0x74, 0x37}, {0x080336A4u, 0x29C, 0x50, 0x30},
    {0x080336E8u, 0x2EC, 0x50, 0x33},
};

typedef struct {
    uint8_t *obj;
    uint32_t offset;
    uint8_t size, chip;
} driver;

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

static void store16(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static int usable(const lumi_leds *leds, const lumi_leds_env *env)
{
    return leds != NULL && env != NULL && env->frame != NULL && env->bus != NULL && env->bus->read != NULL &&
           env->bus->write != NULL && env->bus->write_byte != NULL;
}

static uint32_t get(const lumi_leds_env *env, uint32_t address)
{
    return LUMI_REG_READ(env->bus, address);
}

static void put(const lumi_leds_env *env, uint32_t address, uint32_t value)
{
    LUMI_REG_WRITE(env->bus, address, value);
}

/* The index of the object at an offset, 10 for none: the offsets hashed by ((at * 3) >> 5) & 15,
 * which keeps the ten apart, then the offset checked. */
static inline __attribute__((always_inline)) unsigned int object_at(uint32_t at)
{
    static const uint8_t slot[16] = {0, 10, 10, 7, 1, 4, 9, 2, 6, 10, 10, 3, 10, 10, 8, 5};
    unsigned int i = slot[((at * 3) >> 5) & 15];

    return i < 10 && objects[i].offset == at ? i : 10;
}

/* The driver a block field points at. */
static inline __attribute__((always_inline)) int find(lumi_leds *leds, const lumi_leds_env *env, uint32_t field, driver *d)
{
    uint32_t at = load32(leds->block + field) - env->address, vtable;
    unsigned int i = object_at(at);

    if (i == 10)
        return LUMI_KEYS_UNSUPPORTED;
    vtable = load32(leds->block + at);
    /* The vtables are distinct, so the object at the offset is the one whose vtable it holds
     * when it holds that object's. */
    if (objects[i].vtable != vtable)
        for (i = 0; i < 10 && objects[i].vtable != vtable; ++i)
            ;
    if (i == 10)
        return LUMI_KEYS_UNSUPPORTED;
    d->obj = leds->block + at;
    d->offset = at;
    d->size = objects[i].size;
    d->chip = objects[i].chip;
    return LUMI_KEYS_OK;
}

/* Stock 0x0802B350. y < 1 keeps the index at 19 or below. */
static uint16_t curve(float x)
{
    float y = lumi_vfp_div(x, 255.0f), p, f, a;
    uint32_t i;

    if (y >= 1.0f) {
        a = 1.0f;
    } else {
        p = lumi_vfp_mul(y, 20.0f);
        i = lumi_vcvt_u32(p) & 0xFFu;
        f = lumi_vfp_sub(p, (float)i);
        a = lumi_vfp_mul(lumi_vfp_sub(1.0f, f), lumi_vfp_float(lumi_leds_points[i]));
        a = lumi_fma(f, lumi_vfp_float(lumi_leds_points[(i + 1) & 0xFFu]), a);
    }
    return (uint16_t)lumi_vcvt_u32(lumi_vfp_mul(a, 1023.0f));
}

/* I2C1, stock 0x08021428..0x0802155A. */
static inline __attribute__((always_inline)) void idle(const lumi_leds_env *env)
{
    while (get(env, I2C_SR2) & SR2_BUSY)
        ;
}

static inline __attribute__((always_inline)) int addressed(const lumi_leds_env *env)
{
    uint32_t count = POLLS;

    while (!(get(env, I2C_SR1) & SR1_ADDR) && --count != 0)
        ;
    put(env, I2C_SR1, get(env, I2C_SR1) & ~SR1_ADDR);
    return (get(env, I2C_SR2) & SR2_BUSY) && count != 0;
}

static inline __attribute__((always_inline)) void sent(const lumi_leds_env *env)
{
    uint32_t count = POLLS;

    while (!(get(env, I2C_SR1) & SR1_TXE) && --count != 0)
        ;
}

static inline __attribute__((always_inline)) void address(const lumi_leds_env *env, uint32_t chip)
{
    put(env, I2C_CR1, get(env, I2C_CR1) | CR1_START);
    while (!(get(env, I2C_SR1) & SR1_SB))
        ;
    put(env, I2C_DR, chip << 1);
}

static inline __attribute__((always_inline)) int set_register(const lumi_leds_env *env, uint32_t chip, uint32_t reg, uint32_t value)
{
    LUMI_DIAG_MARK(0x20);
    LUMI_DIAG_MARK(chip);
    address(env, chip);
    LUMI_DIAG_MARK(0x21);
    if (!addressed(env)) {
        LUMI_DIAG_MARK(0x23);
        if (LUMI_FIX_LED_L3) /* no chip answered: the bus is given back */
            put(env, I2C_CR1, get(env, I2C_CR1) | CR1_STOP);
        return 0;
    }
    LUMI_DIAG_MARK(0x22);
    put(env, I2C_DR, reg);
    sent(env);
    put(env, I2C_DR, value);
    sent(env);
    put(env, I2C_CR1, get(env, I2C_CR1) | CR1_STOP);
    LUMI_DIAG_MARK(0x24);
    idle(env);
    LUMI_DIAG_MARK(0x25);
    return 1;
}

/* By DMA when stream 7 still feeds I2C1's DR (task 1 sends the STOP), else
 * polled; count is at least 9, so the polled loop ends. */
static inline __attribute__((always_inline)) void send(lumi_leds *leds, const lumi_leds_env *env, const driver *d, uint32_t from, uint32_t count)
{
    uint32_t at = d->offset + from, end = at + count;

    LUMI_DIAG_MARK(0x28);
    idle(env);
    LUMI_DIAG_MARK(0x29);
    address(env, d->chip);
    LUMI_DIAG_MARK(0x2A);
    if (!addressed(env)) {
        LUMI_DIAG_MARK(0x2B);
        if (LUMI_FIX_LED_L3)
            put(env, I2C_CR1, get(env, I2C_CR1) | CR1_STOP);
        return;
    }
    LUMI_DIAG_MARK(0x2C);
    if (get(env, S7PAR) == I2C_DR) {
        put(env, S7M0AR, env->address + at);
        put(env, S7NDTR, count);
        put(env, S7CR, get(env, S7CR) | 1u);
        put(env, I2C_CR2, get(env, I2C_CR2) | CR2_DMAEN);
        return;
    }
    put(env, I2C_DR, leds->block[at++]);
    sent(env);
    do {
        put(env, I2C_DR, leds->block[at++]);
        sent(env);
    } while (at != end);
    put(env, I2C_CR1, get(env, I2C_CR1) | CR1_STOP);
    idle(env);
}

/* Slot 1. */
static void setup(const lumi_leds_env *env, const driver *d)
{
    uint8_t *o = d->obj;
    unsigned int i;

    switch (d->size) {
    case 0x28:
        o[4] = 0x0F;
        o[0x1D] = 7;
        set_register(env, d->chip, 0, 0x40);
        break;
    case 0x68:
        store16(o + 4, 0x505);
        o[0x46] = 0x4C;
        for (i = 6; i < 0x46; ++i)
            o[i] = 0;
        for (i = 0x47; i < 0x67; ++i)
            o[i] = 0xFF;
        set_register(env, d->chip, 0x6E, 0xFF);
        set_register(env, d->chip, 0, 7);
        break;
    case 0x74:
        store16(o + 4, 0x101);
        o[0x4E] = 0x4A;
        for (i = 6; i < 0x4E; ++i)
            o[i] = 0;
        for (i = 0x4F; i < 0x73; ++i)
            o[i] = 0xFF;
        set_register(env, d->chip, 0x6E, 0xE2);
        set_register(env, d->chip, 0, 7);
        break;
    default:
        store16(o + 4, 0x101);
        o[0x1E] = 0x49;
        for (i = 6; i < 0x1E; i += 2)
            store16(o + i, 0x3FF);
        for (i = 0x1F; i < 0x43; ++i)
            o[i] = 0;
        set_register(env, d->chip, 0x6E, 0xCC);
        set_register(env, d->chip, 0x6F, 0xCC);
        set_register(env, d->chip, 0x70, 0xCC);
        set_register(env, d->chip, 0, 0x63);
        break;
    }
}

/* The 0x68 class's channel index: groups of 4, 4, 8, 4 and 4 with 2 unused
 * between them. */
static uint32_t spread(uint32_t i)
{
    return i + (i <= 3 ? 1u : i <= 7 ? 3u : i <= 0xF ? 5u : i <= 0x13 ? 7u : 9u);
}

/* Slot 2: one channel of the first bank. */
static inline __attribute__((always_inline)) void set_channel(const driver *d, uint8_t ch, uint32_t value)
{
    uint8_t *o = d->obj;

    switch (d->size) {
    case 0x28:
        if (ch <= 0x17)
            o[4 + (uint8_t)(ch + 1)] = (uint8_t)(value >> 8);
        break;
    case 0x68:
        if (ch <= 0x17)
            store16(o + 4 + 2 * (uint8_t)spread(ch), value);
        break;
    case 0x74:
        if (ch <= 0x23)
            store16(o + 4 + 2 * (uint8_t)(ch + 1), value);
        break;
    default:
        if (ch <= 0x23)
            o[0x1F + ch] = (uint8_t)(value >> 8);
        break;
    }
}

/* Slot 3: the first bank. */
static inline __attribute__((always_inline)) void send_frame(lumi_leds *leds, const lumi_leds_env *env, const driver *d)
{
    switch (d->size) {
    case 0x28:
        send(leds, env, d, 4, 0x19);
        break;
    case 0x68:
        send(leds, env, d, 5, 0x41);
        break;
    case 0x74:
        send(leds, env, d, 5, 0x49);
        break;
    default:
        send(leds, env, d, 0x1E, 0x25);
        break;
    }
}

/* Slot 4. */
static inline __attribute__((always_inline)) void latch(const lumi_leds_env *env, const driver *d)
{
    if (d->size == 0x68 || d->size == 0x74)
        set_register(env, d->chip, 0x49, 0);
    else if (d->size == 0x50)
        set_register(env, d->chip, 0x6D, 0);
}

static uint8_t scaled(uint8_t value, float gain)
{
    return (uint8_t)lumi_vcvt_u32(lumi_vfp_mul((float)value, gain));
}

/* Slot 7: the second bank times gain. */
static void scale(const driver *d, float gain)
{
    uint8_t *o = d->obj;
    unsigned int i;

    switch (d->size) {
    case 0x28:
        for (i = 0x1E; i <= 0x25; ++i)
            o[i] = scaled(o[i], gain);
        break;
    case 0x68:
        for (i = 0x47; i <= 0x5E; ++i)
            o[i] = scaled(o[i], gain);
        break;
    case 0x74:
        for (i = 0x4F; i <= 0x72; ++i)
            o[i] = scaled(o[i], gain);
        break;
    default:
        for (i = 0; i < 12; ++i)
            store16(o + 6 + 2 * i, curve(lumi_vfp_mul((float)o[0x43 + i], gain)));
        break;
    }
}

/* Slot 8: a channel group of the second bank. */
static inline __attribute__((always_inline)) void set_group(const driver *d, uint8_t ch, uint32_t value)
{
    uint8_t *o = d->obj, t = (uint8_t)(3 * ch);
    unsigned int i;

    switch (d->size) {
    case 0x28:
        if (ch <= 7)
            o[0x1D + (uint8_t)(ch + 1)] = (uint8_t)value;
        break;
    case 0x68:
        if (ch <= 7)
            for (i = 0; i < 3; ++i)
                o[0x46 + spread((uint8_t)(t + i))] = (uint8_t)value;
        break;
    case 0x74:
        if (ch <= 11)
            for (i = 1; i <= 3; ++i)
                o[0x4E + (uint8_t)(t + i)] = (uint8_t)value;
        break;
    default:
        if (ch <= 11) {
            o[0x43 + ch] = (uint8_t)value;
            store16(o + 6 + 2 * ch, curve((float)value));
        }
        break;
    }
}

/* Slot 9: the second bank. */
static void send_second(lumi_leds *leds, const lumi_leds_env *env, const driver *d)
{
    switch (d->size) {
    case 0x28:
        send(leds, env, d, 0x1D, 9);
        break;
    case 0x68:
        send(leds, env, d, 0x46, 0x21);
        break;
    case 0x74:
        send(leds, env, d, 0x4E, 0x25);
        break;
    default:
        send(leds, env, d, 5, 0x19);
        break;
    }
}

/* Slot 11 of the 0x50 class, stock 0x080216C0. */
static void set_currents(const lumi_leds_env *env, const driver *d, float red, float green, float blue)
{
    set_register(env, d->chip, 0x6E, (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(blue, 204.0f)));
    set_register(env, d->chip, 0x6F, (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(red, 204.0f)));
    set_register(env, d->chip, 0x70, (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(green, 204.0f)));
}

void lumi_leds_init(lumi_leds *leds)
{
    unsigned int i;
    uint8_t *o;
    float x, v;

    if (leds == NULL)
        return;
    for (i = 0; i < LUMI_LEDS_BLOCK_SIZE; ++i)
        leds->block[i] = 0;
    leds->done = 0;
    /* 0x0802F998 (its 1023.0f loaded at 0x0802F978) */
    for (i = 0; i < LUMI_LEDS_CURVE - 1; ++i) {
        x = lumi_vfp_div((float)(int32_t)i, 1023.0f);
        v = lumi_fma(lumi_vfp_mul(x, x), 65535.0f, 0.5f);
        leds->curve[i] = v <= 65535.0f ? (uint16_t)lumi_vcvt_u32(v) : 0xFFFFu;
    }
    leds->curve[LUMI_LEDS_CURVE - 1] = 0xFFFFu;
    /* 0x0802F9E2: what is not 0 */
    leds->block[LUMI_LEDS_CONFIGURATION] = 5;
    for (i = 0; i < 10; ++i) {
        o = leds->block + objects[i].offset;
        store32(o, objects[i].vtable);
        switch (objects[i].size) {
        case 0x28:
            o[0x1D] = 0xFF;
            break;
        case 0x68:
            store16(o + 4, 0xFFFF);
            o[0x46] = 0xFF;
            break;
        case 0x74:
            store16(o + 4, 0xFFFF);
            o[0x4E] = 0xFF;
            break;
        default:
            store16(o + 4, 0x3FF);
            o[0x43] = 0xFF;
            break;
        }
    }
    store32(leds->block + LUMI_LEDS_CEILING, 0x44610000u); /* 900.0f */
    leds->block[LUMI_LEDS_LEVEL] = 0xFF;
    leds->block[LUMI_LEDS_BRIGHTNESS] = 0xFF;
}

static void place(lumi_leds *leds, uint32_t step0, uint32_t step2, uint32_t step1)
{
    store32(leds->block + B, step0);
    store32(leds->block + C, step2);
    store32(leds->block + D, step1);
}

int lumi_leds_start(lumi_leds *leds, const lumi_leds_env *env)
{
    static const uint32_t fields[3] = {B, C, D};
    uint32_t base, first, second, f, i, j, c;
    driver d;
    int status;

    if (!usable(leds, env))
        return LUMI_KEYS_INVALID;
    base = env->address;
    for (i = 0; i < LUMI_LEDS_FRAME; ++i)
        env->frame[i] = 0;
    LUMI_DIAG_I2C(0x06);
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_BUSY_WAIT)
    {
        /* DIAGNOSTIC BUILD ONLY: up to three seconds for BUSY to clear by itself, the lines watched. */
        uint32_t from = LUMI_DIAG_REG(0xE0001004u), all = 0xFFFFFFFFu, any = 0, n = 0, v;

        while ((LUMI_DIAG_REG(0x40005418u) & 2u) != 0 && LUMI_DIAG_REG(0xE0001004u) - from < 540000000u) {
            v = LUMI_DIAG_REG(0x40020410u);
            all &= v;
            any |= v;
            ++n;
        }
        LUMI_DIAG_MARK(0x07);
        LUMI_DIAG_WORD(n);
        LUMI_DIAG_WORD(LUMI_DIAG_REG(0xE0001004u) - from);
        LUMI_DIAG_MARK(all >> 6);
        LUMI_DIAG_MARK(any >> 6);
        LUMI_DIAG_MARK(LUMI_DIAG_REG(0x40005418u));
    }
#endif
    put(env, I2C_CR1, 8);
    put(env, I2C_CR2, 0x0A);
    put(env, S7CR, 0x02000450u);
    put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x08000000u);
    put(env, S7PAR, I2C_DR);
    put(env, LUMI_LEDS_NVIC_ICPR1, 0x8000);
    env->bus->write_byte(env->bus->context, LUMI_LEDS_NVIC_IPR47, 0x30);
    put(env, LUMI_LEDS_NVIC_ISER1, 0x8000);
    put(env, I2C_TRISE, 3);
    put(env, I2C_CCR, 0xC004);
    put(env, I2C_CR1, get(env, I2C_CR1) | CR1_PE);
    LUMI_DIAG_MARK(0x01);
    LUMI_DIAG_MARK(leds->block[LUMI_LEDS_CONFIGURATION]);

    while (leds->block[LUMI_LEDS_CONFIGURATION] == 5) {
        LUMI_DIAG_MARK(0x02);
        if (set_register(env, 0x28, 0, 0x40)) {
            leds->block[LUMI_LEDS_CONFIGURATION] = 0;
            place(leds, base + 0x004, base + 0x02C, base + 0x054);
            continue;
        }
        first = (uint32_t)set_register(env, 0x35, 0x7F, 0);
        if (first) {
            leds->block[LUMI_LEDS_CONFIGURATION] = 1;
            place(leds, base + 0x07C, base + 0x0E4, base + 0x14C);
            continue;
        }
        second = (uint32_t)set_register(env, 0x34, 0x7F, 0);
        if (second) {
            leds->block[LUMI_LEDS_CONFIGURATION] = 3;
            place(leds, base + 0x1B4, first, base + 0x228);
            continue;
        }
        if (set_register(env, 0x30, 0x7F, 0)) {
            leds->block[LUMI_LEDS_CONFIGURATION] = 4;
            place(leds, base + 0x29C, second, base + 0x2EC);
        }
    }

    LUMI_DIAG_MARK(0x03);
    LUMI_DIAG_MARK(leds->block[LUMI_LEDS_CONFIGURATION]);
    /* 0x08020998 */
    for (f = 0; f < 3; ++f) {
        LUMI_DIAG_MARK(0x04);
        if (load32(leds->block + fields[f]) == 0)
            continue;
        if ((status = find(leds, env, fields[f], &d)) != LUMI_KEYS_OK)
            return status;
        setup(env, &d);
        if (d.size == 0x50) /* slot 10 */
            set_currents(env, &d, 1.0f, 0.44f, 0.4f);
    }
    LUMI_DIAG_MARK(0x05);
    if (leds->block[LUMI_LEDS_CONFIGURATION] <= 1) {
        for (i = 0; i < 8; ++i) {
            c = (uint8_t)(3 * lumi_leds_channels[LOW + i]);
            for (f = 0; f < 3; ++f) {
                if ((status = find(leds, env, fields[f], &d)) != LUMI_KEYS_OK)
                    return status;
                for (j = 0; j < 3; ++j)
                    set_channel(&d, (uint8_t)(c + j), 0);
            }
        }
    } else {
        for (i = 0; i < 12; ++i) {
            if ((status = find(leds, env, B, &d)) != LUMI_KEYS_OK)
                return status;
            c = (uint8_t)(3 * lumi_leds_channels[FIRST + i]);
            for (j = 0; j < 3; ++j)
                set_channel(&d, (uint8_t)(c + j), 0);
            if ((status = find(leds, env, D, &d)) != LUMI_KEYS_OK)
                return status;
            c = (uint8_t)(3 * lumi_leds_channels[SECOND + i]);
            for (j = 0; j < 3; ++j)
                set_channel(&d, (uint8_t)(c + j), 0);
        }
    }
    return LUMI_KEYS_OK;
}

__attribute__((always_inline)) static inline void irq(lumi_leds *leds, const lumi_leds_env *env)
{
    uint32_t done;

    done = get(env, DMA_HISR) & 0x08000000u;
    if (done)
        put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x08000000u);
    /* The four other flags, in stock's order: 0x04000000, 0x02000000, 0x01000000, 0x00400000. */
    if (get(env, DMA_HISR) & 0x04000000u)
        put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x04000000u);
    if (get(env, DMA_HISR) & 0x02000000u)
        put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x02000000u);
    if (get(env, DMA_HISR) & 0x01000000u)
        put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x01000000u);
    if (get(env, DMA_HISR) & 0x00400000u)
        put(env, DMA_HIFCR, get(env, DMA_HIFCR) | 0x00400000u);
    if (done)
        leds->done = 1;
}

int lumi_leds_irq(lumi_leds *leds, const lumi_leds_env *env)
{
    LUMI_REQUIRE(usable(leds, env), LUMI_KEYS_INVALID);
    irq(leds, env);
    return LUMI_KEYS_OK;
}

#ifdef LUMI_DEVICE
/* The device's LED DMA interrupt (vector 63) is the handler itself, on the one
 * static state (lumi_application.c has it for every other build). */
void lumi_led_dma_interrupt(void)
{
    irq(&lumi_state_leds, &lumi_state_leds_env);
}
#endif

int lumi_leds_task(lumi_leds *leds, const lumi_leds_env *env)
{
    LUMI_REQUIRE(usable(leds, env), LUMI_KEYS_INVALID);
    if (!leds->done || !(get(env, I2C_SR1) & SR1_TXE))
        return LUMI_KEYS_OK;
    put(env, I2C_CR1, get(env, I2C_CR1) | CR1_STOP);
    leds->done = 0;
    return lumi_leds_step(leds, env);
}

/* Slot 9 (second) or 3 of step's driver: 0, then 2 when set, else 1. */
static int send_step(lumi_leds *leds, const lumi_leds_env *env, uint8_t step, int second)
{
    uint32_t field = step == 0 ? B : step == 2 ? C : D;
    driver d;
    int status;

    if (step == 2 && load32(leds->block + C) == 0)
        return LUMI_KEYS_OK;
    if ((status = find(leds, env, field, &d)) != LUMI_KEYS_OK)
        return status;
    if (second)
        send_second(leds, env, &d);
    else
        send_frame(leds, env, &d);
    return LUMI_KEYS_OK;
}

int lumi_leds_step(lumi_leds *leds, const lumi_leds_env *env)
{
    static const uint32_t fields[3] = {B, D, C};
    uint8_t *b, step, limit;
    driver d;
    int status;
    unsigned int f;

    LUMI_REQUIRE(usable(leds, env), LUMI_KEYS_INVALID);
    b = leds->block;
    limit = b[LUMI_LEDS_CONFIGURATION] < 2 ? 3 : 2;
    if (b[LUMI_LEDS_SECOND]) {
        step = b[LUMI_LEDS_STEP];
        if (step < limit) {
            b[LUMI_LEDS_LATCHED] = 0;
            b[LUMI_LEDS_STEP] = (uint8_t)(step + 1);
            return send_step(leds, env, step, 1);
        }
        b[LUMI_LEDS_SECOND] = 0;
        b[LUMI_LEDS_STEP] = 0;
    }
    step = b[LUMI_LEDS_STEP];
    if (step < limit) {
        b[LUMI_LEDS_STEP] = (uint8_t)(step + 1);
        return send_step(leds, env, step, 0);
    }
    b[LUMI_LEDS_STEP] = 0;
    b[LUMI_LEDS_LATCHED] = 1;
    for (f = 0; f < 3; ++f) {
        if (fields[f] == C && load32(b + C) == 0)
            break;
        if ((status = find(leds, env, fields[f], &d)) != LUMI_KEYS_OK)
            return status;
        latch(env, &d);
    }
    return LUMI_KEYS_OK;
}

/* Stock 0x0802B45C's first-bank value of one colour component. */
static inline __attribute__((always_inline)) uint16_t shade(const lumi_leds *leds, uint32_t c, float k)
{
    uint32_t i = (uint16_t)lumi_vcvt_u32(lumi_vfp_mul((float)(int32_t)((c << 2) & 0x3FCu), k));

    return i < LUMI_LEDS_CURVE ? leds->curve[i] : 0xFFFFu;
}

int lumi_leds_key(lumi_leds *leds, const lumi_leds_env *env, uint8_t key, uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFFu, g = (rgb >> 8) & 0xFFu, b = rgb & 0xFFu, m, field, i;
    uint16_t level[3];
    uint8_t ch, c, *sum;
    float k;
    driver d;
    int status;

    LUMI_REQUIRE(usable(leds, env), LUMI_KEYS_INVALID);
    m = r > g && r > b ? r : g > b ? g : b;
    if ((status = find(leds, env, B, &d)) != LUMI_KEYS_OK)
        return status;
    k = d.size == 0x28 || d.size == 0x50 ? lumi_vfp_div(255.0f, (float)m) : 1.0f; /* slot 12 */
    level[0] = shade(leds, r, k);
    level[1] = shade(leds, g, k);
    level[2] = shade(leds, b, k);
    if (d.size != 0x50) { /* slot 10 */
        level[1] = (uint16_t)lumi_vcvt_u32(lumi_vfp_mul((float)level[1], 0.62f));
        level[2] = (uint16_t)lumi_vcvt_u32(lumi_vfp_mul((float)level[2], 0.415f));
    }
    for (i = 0; i < 3; ++i) {
        sum = leds->block + LUMI_LEDS_SUMS + 4 * i;
        store32(sum, load32(sum) + (uint8_t)lumi_vcvt_u32(lumi_vfp_div((float)(int32_t)(level[i] >> 8), k)));
    }

    if (leds->block[LUMI_LEDS_CONFIGURATION] <= 1) {
        ch = lumi_leds_channels[LOW + (key & 7)];
        field = key <= 7 ? B : key <= 15 ? C : key == 24 ? 0 : D;
    } else if (key <= 11) {
        ch = lumi_leds_channels[FIRST + key];
        field = B;
    } else {
        ch = lumi_leds_channels[SECOND + key % 12];
        field = key == 24 ? 0 : D;
    }
    if (field != 0) {
        /* The driver of B is the one already found. */
        if (field != B && (status = find(leds, env, field, &d)) != LUMI_KEYS_OK)
            return status;
        c = (uint8_t)(3 * ch);
        set_channel(&d, c, level[2]);
        set_channel(&d, (uint8_t)(c + 1), level[0]);
        set_channel(&d, (uint8_t)(c + 2), level[1]);
        set_group(&d, ch, m);
    }
    leds->block[LUMI_LEDS_SECOND] = 1;
    return LUMI_KEYS_OK;
}

int lumi_leds_brightness(lumi_leds *leds, const lumi_leds_env *env, uint8_t brightness, int limit)
{
    static const uint32_t fields[3] = {B, C, D};
    uint8_t *b, level;
    float ceiling, gain;
    driver d;
    int status;
    unsigned int f;

    LUMI_REQUIRE(usable(leds, env), LUMI_KEYS_INVALID);
    b = leds->block;
    store32(b + LUMI_LEDS_SUMS + 4, 0);
    store32(b + LUMI_LEDS_SUMS + 8, 0);
    store32(b + LUMI_LEDS_SUMS, 0);
    b[LUMI_LEDS_BRIGHTNESS] = brightness;
    if (limit) {
        ceiling = lumi_vfp_mul(lumi_vfp_div(lumi_vfp_float(load32(b + LUMI_LEDS_CEILING)), 0.0f), 255.0f);
        if (ceiling < 0.0f)
            ceiling = 0.0f;
        else if (ceiling > 255.5f)
            ceiling = 255.5f;
        level = (uint8_t)lumi_vcvt_u32(ceiling);
        if (level >= brightness)
            level = brightness;
        gain = lumi_vfp_div((float)level, 255.0f);
        for (f = 0; f < 3; ++f) {
            if (fields[f] == C && load32(b + C) == 0)
                continue;
            if ((status = find(leds, env, fields[f], &d)) != LUMI_KEYS_OK)
                return status;
            scale(&d, gain);
        }
        b[LUMI_LEDS_SECOND] = 1;
        b[LUMI_LEDS_LEVEL] = level;
    }
    return lumi_leds_step(leds, env);
}
