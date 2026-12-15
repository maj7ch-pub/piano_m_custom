#include "lumi_leds.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CR1 0x40005400u
#define CR2 0x40005404u
#define DR 0x40005410u
#define SR1 0x40005414u
#define SR2 0x40005418u
#define HISR 0x40026004u
#define HIFCR 0x4002600Cu
#define S7CR 0x400260B8u
#define S7NDTR 0x400260BCu
#define S7PAR 0x400260C0u
#define S7M0AR 0x400260C4u
#define BASE LUMI_LEDS_ADDRESS

/* The register model: memory, but for an I2C bus that START makes busy and
 * STOP (or the third busy SR2 read) frees. SR1 shows SB until the address
 * byte, then ADDR from poll ack_delay when the chip answers, and TxE from
 * poll txe_delay after each DR write; the SR2 read clears ADDR. HIFCR reads 0
 * and its writes clear HISR's bits. */
typedef struct {
    char kind;
    uint32_t address, value;
} access;

static access trace[8192];
static unsigned int traced, sr1_reads;
static uint32_t addresses[64], values[64];
static unsigned int registers;
static uint8_t chips[64]; /* every address phase's chip */
static unsigned int addressed;
static uint8_t answering[128];
static unsigned int deaf; /* address phases left that no chip answers */
static unsigned int ack_delay, txe_delay, polls, busy_reads;
static int busy, starting, acked;
static uint32_t hisr;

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
    if (address == SR1) {
        value = (starting ? 0x01u : 0) | (acked && polls >= ack_delay ? 0x02u : 0) |
                (!starting && polls >= txe_delay ? 0x80u : 0);
        ++polls;
        ++sr1_reads;
    } else if (address == SR2) {
        value = busy ? 0x02u : 0;
        acked = 0;
        if (busy && ++busy_reads >= 3)
            busy = 0;
    } else if (address == HISR) {
        value = hisr;
    } else if (address == HIFCR) {
        value = 0;
    } else {
        value = *reg(address);
    }
    record('r', address, value);
    return value;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    record('w', address, value);
    if (address == CR1) {
        if (value & 0x100u) {
            busy = starting = 1;
            busy_reads = 0;
        }
        if (value & 0x200u)
            busy = 0;
        value &= ~0x300u;
    } else if (address == DR) {
        polls = 0;
        if (starting) {
            starting = 0;
            if (addressed < sizeof chips)
                chips[addressed] = (uint8_t)(value >> 1);
            ++addressed;
            acked = deaf == 0 && answering[(value >> 1) & 0x7Fu];
            if (deaf != 0)
                --deaf;
        }
    } else if (address == HIFCR) {
        hisr &= ~value;
        return;
    }
    *reg(address) = value;
}

static void model_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    record('b', address, value);
}

static const lumi_leds_bus bus = {NULL, model_read, model_write, model_write_byte};
static uint32_t frame[LUMI_LEDS_FRAME];
static const lumi_leds_env env = {BASE, frame, &bus};
static lumi_leds leds;

static const uint8_t config0[] = {0x28, 0x2A, 0x2B}, config1[] = {0x35, 0x34, 0x37}, config3[] = {0x34, 0x37},
                     config4[] = {0x30, 0x33};

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t field(unsigned int offset)
{
    return load32(leds.block + offset);
}

static uint32_t get(uint32_t address)
{
    return *reg(address);
}

static unsigned int seen(char kind, uint32_t address, uint32_t value)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced && i < sizeof trace / sizeof trace[0]; ++i)
        n += trace[i].kind == kind && trace[i].address == address && trace[i].value == value;
    return n;
}

static unsigned int writes(uint32_t address)
{
    unsigned int i, n = 0;

    for (i = 0; i < traced && i < sizeof trace / sizeof trace[0]; ++i)
        n += trace[i].kind == 'w' && trace[i].address == address;
    return n;
}

static int is(unsigned int i, char kind, uint32_t address, uint32_t value)
{
    return trace[i].kind == kind && trace[i].address == address && trace[i].value == value;
}

/* The constructors, then main's set-up with the given chips answering. */
static void boot(const uint8_t *answer, unsigned int n)
{
    unsigned int i;

    registers = traced = sr1_reads = addressed = deaf = 0;
    ack_delay = txe_delay = polls = busy_reads = 0;
    busy = starting = acked = 0;
    hisr = 0;
    memset(answering, 0, sizeof answering);
    for (i = 0; i < n; ++i)
        answering[answer[i]] = 1;
    lumi_leds_init(&leds);
    assert(lumi_leds_start(&leds, &env) == LUMI_KEYS_OK);
}

/* The stream 7 interrupt after a transfer, then task 1 with TxE. */
static void transferred(void)
{
    hisr = 0x08000000u;
    assert(lumi_leds_irq(&leds, &env) == LUMI_KEYS_OK && leds.done == 1);
    assert(lumi_leds_task(&leds, &env) == LUMI_KEYS_OK && leds.done == 0);
}

static void test_init(void)
{
    lumi_leds_init(&leds);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 5 && leds.done == 0);
    assert(field(0x004) == 0x08033450u && field(0x02C) == 0x08033494u && field(0x14C) == 0x08033660u);
    assert(field(0x1B4) == 0x08033550u && field(0x29C) == 0x080336A4u && field(0x2EC) == 0x080336E8u);
    assert(leds.block[0x004 + 0x1D] == 0xFF && leds.block[0x004 + 4] == 0);
    assert(leds.block[0x07C + 4] == 0xFF && leds.block[0x07C + 5] == 0xFF && leds.block[0x07C + 0x46] == 0xFF);
    assert(leds.block[0x228 + 4] == 0xFF && leds.block[0x228 + 0x4E] == 0xFF && leds.block[0x228 + 0x4F] == 0);
    assert(leds.block[0x29C + 4] == 0xFF && leds.block[0x29C + 5] == 0x03 && leds.block[0x29C + 0x43] == 0xFF);
    assert(field(LUMI_LEDS_DRIVERS) == 0 && field(LUMI_LEDS_DRIVERS + 8) == 0);
    assert(field(LUMI_LEDS_CEILING) == 0x44610000u && field(LUMI_LEDS_SUMS) == 0);
    assert(leds.block[LUMI_LEDS_LEVEL] == 0xFF && leds.block[LUMI_LEDS_BRIGHTNESS] == 0xFF);
    assert(leds.block[LUMI_LEDS_SECOND] == 0 && leds.block[LUMI_LEDS_STEP] == 0 && leds.block[LUMI_LEDS_LATCHED] == 0);
    /* The RAM curve table, fused: (i / 1023)^2 * 65535 + 0.5. */
    assert(leds.curve[0] == 0 && leds.curve[1] == 0 && leds.curve[255] == 4072 && leds.curve[256] == 4104);
    assert(leds.curve[512] == 16416 && leds.curve[1020] == 65151u && leds.curve[1022] == 65407u);
    assert(leds.curve[1023] == 0xFFFFu);
    assert(lumi_leds_points[0] == 0 && lumi_leds_points[11] == 0x3DCCCCCDu && lumi_leds_points[20] == 0x3F800000u);
    assert(lumi_leds_channels[0] == 4 && lumi_leds_channels[8] == 8 && lumi_leds_channels[19] == 5);
    assert(lumi_leds_channels[20] == 5 && lumi_leds_channels[31] == 3);
}

static void test_start(void)
{
    unsigned int i;

    for (i = 0; i < LUMI_LEDS_FRAME; ++i)
        frame[i] = 0xA5A5A5A5u;
    boot(config0, 3);
    for (i = 0; i < LUMI_LEDS_FRAME; ++i)
        assert(frame[i] == 0);
    assert(is(0, 'w', CR1, 8) && is(1, 'w', CR2, 0x0A) && is(2, 'w', S7CR, 0x02000450u));
    assert(is(3, 'r', HIFCR, 0) && is(4, 'w', HIFCR, 0x08000000u) && is(5, 'w', S7PAR, DR));
    assert(is(6, 'w', 0xE000E284u, 0x8000) && is(7, 'b', 0xE000E42Fu, 0x30) && is(8, 'w', 0xE000E104u, 0x8000));
    assert(is(9, 'w', 0x40005420u, 3) && is(10, 'w', 0x4000541Cu, 0xC004) && is(11, 'r', CR1, 8));
    assert(is(12, 'w', CR1, 9) && is(13, 'r', CR1, 9) && is(14, 'w', CR1, 0x109) && is(16, 'w', DR, 0x50));
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 0 && field(LUMI_LEDS_DRIVERS) == BASE + 0x004);
    assert(field(LUMI_LEDS_DRIVERS + 4) == BASE + 0x02C && field(LUMI_LEDS_DRIVERS + 8) == BASE + 0x054);
    /* The probe, then each driver's set-up in the order +0x33C, +0x340, +0x344. */
    assert(addressed == 4 && chips[0] == 0x28 && chips[1] == 0x28 && chips[2] == 0x2A && chips[3] == 0x2B);
    assert(seen('w', DR, 0x40) == 4 && seen('w', CR1, 0x209) == 4);
    assert(leds.block[0x004 + 4] == 0x0F && leds.block[0x004 + 0x1D] == 7 && leds.block[0x054 + 4] == 0x0F);

    boot(config1, 3);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 1 && field(LUMI_LEDS_DRIVERS) == BASE + 0x07C);
    assert(field(LUMI_LEDS_DRIVERS + 4) == BASE + 0x0E4 && field(LUMI_LEDS_DRIVERS + 8) == BASE + 0x14C);
    assert(addressed == 8 && chips[0] == 0x28 && chips[1] == 0x35 && chips[2] == 0x34 && chips[3] == 0x34);
    assert(chips[4] == 0x35 && chips[6] == 0x37 && chips[7] == 0x37);
    /* The failed address phase: 1000 polls, no STOP. */
    assert(seen('w', CR1, 0x209) == 7);
    assert(leds.block[0x07C + 4] == 5 && leds.block[0x07C + 5] == 5 && leds.block[0x07C + 0x46] == 0x4C);
    assert(leds.block[0x07C + 0x47] == 0xFF && leds.block[0x07C + 0x66] == 0xFF && leds.block[0x07C + 0x67] == 0);

    boot(config3, 2);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 3 && field(LUMI_LEDS_DRIVERS) == BASE + 0x1B4);
    assert(field(LUMI_LEDS_DRIVERS + 4) == 0 && field(LUMI_LEDS_DRIVERS + 8) == BASE + 0x228);
    assert(addressed == 7 && chips[2] == 0x34 && chips[3] == 0x34 && chips[5] == 0x37 && chips[6] == 0x37);
    assert(leds.block[0x1B4 + 4] == 1 && leds.block[0x1B4 + 5] == 1 && leds.block[0x1B4 + 0x4E] == 0x4A);
    assert(leds.block[0x228 + 0x4F] == 0xFF && leds.block[0x228 + 0x72] == 0xFF && seen('w', DR, 0xE2) == 2);

    /* Configuration 4: set-up, then the currents 0.4, 1.0, 0.44 times 204. */
    boot(config4, 2);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 4 && field(LUMI_LEDS_DRIVERS) == BASE + 0x29C);
    assert(field(LUMI_LEDS_DRIVERS + 4) == 0 && field(LUMI_LEDS_DRIVERS + 8) == BASE + 0x2EC);
    assert(addressed == 4 + 14 && chips[3] == 0x30 && chips[10] == 0x30 && chips[11] == 0x33);
    assert(seen('w', DR, 81) == 2 && seen('w', DR, 89) == 2 && seen('w', DR, 0x63) == 2);
    assert(leds.block[0x29C + 4] == 1 && leds.block[0x29C + 6] == 0xFF && leds.block[0x29C + 7] == 3);
    assert(leds.block[0x29C + 0x1C] == 0xFF && leds.block[0x29C + 0x1E] == 0x49 && leds.block[0x29C + 0x43] == 0xFF);

    /* Nobody answers the first round: the probe starts again at 0x28. */
    registers = traced = addressed = 0;
    memset(answering, 0, sizeof answering);
    answering[0x28] = answering[0x2A] = answering[0x2B] = 1;
    deaf = 4;
    lumi_leds_init(&leds);
    assert(lumi_leds_start(&leds, &env) == LUMI_KEYS_OK);
    assert(leds.block[LUMI_LEDS_CONFIGURATION] == 0 && addressed == 8 && chips[3] == 0x30 && chips[4] == 0x28);
}

static void test_irq(void)
{
    boot(config0, 3);
    traced = 0;
    hisr = 0x0FC00000u;
    assert(lumi_leds_irq(&leds, &env) == LUMI_KEYS_OK && leds.done == 1 && hisr == 0x00800000u);
    assert(is(0, 'r', HISR, 0x0FC00000u) && is(1, 'r', HIFCR, 0) && is(2, 'w', HIFCR, 0x08000000u));
    assert(is(3, 'r', HISR, 0x07C00000u) && is(5, 'w', HIFCR, 0x04000000u));
    assert(is(12, 'r', HISR, 0x00C00000u) && is(14, 'w', HIFCR, 0x00400000u) && traced == 15);
    leds.done = 0;
    traced = 0;
    hisr = 0x02000000u;
    assert(lumi_leds_irq(&leds, &env) == LUMI_KEYS_OK && leds.done == 0 && hisr == 0 && traced == 7);
}

static void test_frame(void)
{
    boot(config0, 3);
    traced = 0;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_STEP] == 1);
    assert(get(S7M0AR) == BASE + 0x008 && get(S7NDTR) == 0x19 && get(S7CR) == 0x02000451u && get(CR2) == 0x80A);
    assert(chips[addressed - 1] == 0x28 && seen('w', CR1, 0x209) == 0);
    /* Task 1 waits for the transfer, then for TxE. */
    traced = 0;
    assert(lumi_leds_task(&leds, &env) == LUMI_KEYS_OK && traced == 0);
    hisr = 0x08000000u;
    assert(lumi_leds_irq(&leds, &env) == LUMI_KEYS_OK && leds.done == 1);
    txe_delay = 100000;
    traced = 0;
    assert(lumi_leds_task(&leds, &env) == LUMI_KEYS_OK && traced == 1 && leds.done == 1);
    txe_delay = 0;
    assert(lumi_leds_task(&leds, &env) == LUMI_KEYS_OK && leds.done == 0 && seen('w', CR1, 0x209) == 1);
    assert(leds.block[LUMI_LEDS_STEP] == 2 && get(S7M0AR) == BASE + 0x058 && chips[addressed - 1] == 0x2B);
    transferred();
    assert(leds.block[LUMI_LEDS_STEP] == 3 && get(S7M0AR) == BASE + 0x030 && chips[addressed - 1] == 0x2A);
    /* The last transfer: latched; the 0x28 class has no latch register. */
    addressed = 0;
    transferred();
    assert(leds.block[LUMI_LEDS_STEP] == 0 && leds.block[LUMI_LEDS_LATCHED] == 1 && addressed == 0);

    /* Configuration 3: two drivers; the second banks first when asked. */
    boot(config3, 2);
    leds.block[LUMI_LEDS_SECOND] = 1;
    leds.block[LUMI_LEDS_LATCHED] = 1;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_LATCHED] == 0);
    assert(get(S7M0AR) == BASE + 0x1B4 + 0x4E && get(S7NDTR) == 0x25 && chips[addressed - 1] == 0x34);
    transferred();
    assert(get(S7M0AR) == BASE + 0x228 + 0x4E && chips[addressed - 1] == 0x37 && leds.block[LUMI_LEDS_STEP] == 2);
    transferred();
    assert(leds.block[LUMI_LEDS_SECOND] == 0 && leds.block[LUMI_LEDS_STEP] == 1);
    assert(get(S7M0AR) == BASE + 0x1B4 + 5 && get(S7NDTR) == 0x49 && chips[addressed - 1] == 0x34);
    transferred();
    assert(get(S7M0AR) == BASE + 0x228 + 5 && chips[addressed - 1] == 0x37);
    traced = addressed = 0;
    transferred();
    assert(leds.block[LUMI_LEDS_LATCHED] == 1 && addressed == 2 && chips[0] == 0x34 && chips[1] == 0x37);
    assert(seen('w', DR, 0x49) == 2);

    /* Back-to-back steps: the next transfer waits out the busy bus. */
    boot(config1, 3);
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && lumi_leds_step(&leds, &env) == LUMI_KEYS_OK);
    assert(get(S7M0AR) == BASE + 0x14C + 5 && get(S7NDTR) == 0x41 && chips[addressed - 1] == 0x37);
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && get(S7M0AR) == BASE + 0x0E4 + 5);
    leds.block[LUMI_LEDS_SECOND] = 1;
    leds.block[LUMI_LEDS_STEP] = 0;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && get(S7M0AR) == BASE + 0x07C + 0x46);
    assert(get(S7NDTR) == 0x21);
}

static void test_polled(void)
{
    unsigned int i, k = 0;

    boot(config0, 3);
    *reg(S7PAR) = 0;
    traced = sr1_reads = 0;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && writes(DR) == 1 + 0x19);
    for (i = 0; i < traced; ++i)
        if (trace[i].kind == 'w' && trace[i].address == DR && k++ != 0)
            assert(trace[i].value == leds.block[0x004 + 4 + k - 2]);
    assert(seen('w', CR1, 0x209) == 1 && get(S7NDTR) == 0 && trace[traced - 1].address == SR2);
    /* No TxE: 1000 polls per byte. */
    boot(config0, 3);
    *reg(S7PAR) = 0;
    txe_delay = 100000;
    sr1_reads = 0;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && sr1_reads == 3 + 0x19 * 1000);

    /* ADDR on the 1000th poll is in time; on the 1001st, the transfer stops. */
    boot(config0, 3);
    ack_delay = 999;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && get(S7NDTR) == 0x19);
    *reg(S7NDTR) = 0;
    ack_delay = 1000;
    traced = sr1_reads = 0;
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_OK && get(S7NDTR) == 0 && sr1_reads == 1 + 1000 + 1);
    assert(leds.block[LUMI_LEDS_STEP] == 2 && writes(DR) == 1 && seen('w', CR1, 0x209) == 0);
}

static void test_key(void)
{
    uint8_t before[LUMI_LEDS_BLOCK_SIZE], *o;
    unsigned int i;

    /* Configuration 0: k = 255 / m; green and blue scaled by 0.62 and 0.415. */
    boot(config0, 3);
    traced = 0;
    assert(lumi_leds_key(&leds, &env, 0, 0xAAFF8040u) == LUMI_KEYS_OK && traced == 0);
    o = leds.block + 0x004;
    assert(o[4 + 13] == 1703 >> 8 && o[4 + 14] == 65151 >> 8 && o[4 + 15] == 10177 >> 8 && o[0x1D + 5] == 0xFF);
    assert(field(LUMI_LEDS_SUMS) == 254 && field(LUMI_LEDS_SUMS + 4) == 39 && field(LUMI_LEDS_SUMS + 8) == 6);
    assert(leds.block[LUMI_LEDS_SECOND] == 1);
    assert(lumi_leds_key(&leds, &env, 9, 0x00FF8040u) == LUMI_KEYS_OK && field(LUMI_LEDS_SUMS) == 2 * 254);
    o = leds.block + 0x02C;
    assert(o[4 + 17] == 254 && o[0x1D + 6] == 0xFF);
    assert(lumi_leds_key(&leds, &env, 23, 0x00FF8040u) == LUMI_KEYS_OK);
    o = leds.block + 0x054;
    assert(o[4 + 10] == 6 && o[4 + 11] == 254 && o[4 + 12] == 39 && o[0x1D + 4] == 0xFF);
    /* Key 24: the sums and the flag only. Black: k is infinite, every value 0. */
    memcpy(before, leds.block, sizeof before);
    assert(lumi_leds_key(&leds, &env, 24, 0x00FF8040u) == LUMI_KEYS_OK && field(LUMI_LEDS_SUMS) == 4 * 254);
    for (i = 0; i < LUMI_LEDS_BLOCK_SIZE; ++i)
        assert(before[i] == leds.block[i] || (i >= LUMI_LEDS_SUMS && i < LUMI_LEDS_SUMS + 12));
    assert(lumi_leds_key(&leds, &env, 0, 0) == LUMI_KEYS_OK);
    o = leds.block + 0x004;
    assert(o[4 + 13] == 0 && o[4 + 14] == 0 && o[4 + 15] == 0 && o[0x1D + 5] == 0 && field(LUMI_LEDS_SUMS) == 4 * 254);

    /* Configuration 1: 1.0 for k; 16 bits per channel, groups with gaps. */
    boot(config1, 3);
    assert(lumi_leds_key(&leds, &env, 2, 0x00FF8040u) == LUMI_KEYS_OK);
    o = leds.block + 0x07C;
    assert(load32(o + 4 + 2 * 25) == (1703u | 65151u << 16) && o[4 + 2 * 29] == (10177 & 0xFF));
    assert(lumi_leds_key(&leds, &env, 2, 0x00400000u) == LUMI_KEYS_OK && load32(o + 4 + 2 * 25) == 4104u << 16);
    assert(o[0x46 + 25] == 0x40 && o[0x46 + 26] == 0x40 && o[0x46 + 29] == 0x40 && o[0x46 + 27] == 0xFF);

    /* Configuration 4: the second bank through the curve; no green or blue scaling. */
    boot(config4, 2);
    assert(lumi_leds_key(&leds, &env, 0, 0x00804020u) == LUMI_KEYS_OK);
    o = leds.block + 0x29C;
    assert(o[0x1F + 24] == 15 && o[0x1F + 25] == 254 && o[0x1F + 26] == 63 && o[0x43 + 8] == 128);
    assert(o[6 + 16] == 69 && o[6 + 17] == 0);
    assert(field(LUMI_LEDS_SUMS) == 127 && field(LUMI_LEDS_SUMS + 4) == 31 && field(LUMI_LEDS_SUMS + 8) == 7);
    assert(lumi_leds_key(&leds, &env, 12, 0x00FFFFFFu) == LUMI_KEYS_OK);
    o = leds.block + 0x2EC;
    assert(o[0x1F + 15] == 254 && o[0x43 + 5] == 0xFF && o[6 + 10] == (1023 & 0xFF) && o[6 + 11] == 1023 >> 8);
}

static void test_brightness(void)
{
    uint8_t *o = leds.block + 0x004;

    boot(config0, 3);
    assert(lumi_leds_key(&leds, &env, 0, 0x00FF8040u) == LUMI_KEYS_OK);
    leds.block[LUMI_LEDS_SECOND] = 0;
    leds.block[0x02C + 0x1E] = 100;
    /* Without the limit: the brightness, the sums cleared, the frame. */
    assert(lumi_leds_brightness(&leds, &env, 200, 0) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_BRIGHTNESS] == 200);
    assert(field(LUMI_LEDS_SUMS) == 0 && field(LUMI_LEDS_SUMS + 8) == 0 && leds.block[LUMI_LEDS_LEVEL] == 0xFF);
    assert(o[0x1D + 5] == 0xFF && leds.block[LUMI_LEDS_STEP] == 1 && get(S7M0AR) == BASE + 0x008);
    /* The ceiling 900 / 0 is no limit: the brightness, and the second banks first. */
    leds.block[LUMI_LEDS_STEP] = 0;
    assert(lumi_leds_brightness(&leds, &env, 128, 1) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_LEVEL] == 128);
    assert(o[0x1D + 5] == 128 && leds.block[0x02C + 0x1E] == 50 && leds.block[LUMI_LEDS_SECOND] == 1);
    assert(get(S7M0AR) == BASE + 0x004 + 0x1D && get(S7NDTR) == 9);
    /* A ceiling of 0 (NaN) or below 0 (-inf): dark. */
    o[0x1D + 5] = 0xFF;
    leds.block[LUMI_LEDS_CEILING] = leds.block[LUMI_LEDS_CEILING + 1] = 0;
    leds.block[LUMI_LEDS_CEILING + 2] = leds.block[LUMI_LEDS_CEILING + 3] = 0;
    assert(lumi_leds_brightness(&leds, &env, 128, 1) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_LEVEL] == 0);
    assert(o[0x1D + 5] == 0);
    o[0x1D + 5] = 0xFF;
    leds.block[LUMI_LEDS_CEILING + 2] = 0x80;
    leds.block[LUMI_LEDS_CEILING + 3] = 0xBF;
    assert(lumi_leds_brightness(&leds, &env, 128, 1) == LUMI_KEYS_OK && leds.block[LUMI_LEDS_LEVEL] == 0);
    assert(o[0x1D + 5] == 0);

    /* Configuration 4: the curve of the scaled byte; step 2's driver is null. */
    boot(config4, 2);
    assert(lumi_leds_key(&leds, &env, 0, 0x00804020u) == LUMI_KEYS_OK);
    assert(lumi_leds_brightness(&leds, &env, 128, 1) == LUMI_KEYS_OK);
    assert(leds.block[0x29C + 6 + 16] == 18 && leds.block[0x29C + 6 + 17] == 0);
}

static void test_null(void)
{
    lumi_leds_bus partial = bus;
    lumi_leds_env broken = env;

    boot(config0, 3);
    assert(lumi_leds_start(NULL, &env) == LUMI_KEYS_INVALID);
    assert(lumi_leds_irq(&leds, NULL) == LUMI_KEYS_INVALID);
    broken.frame = NULL;
    assert(lumi_leds_task(&leds, &broken) == LUMI_KEYS_INVALID);
    broken = env;
    broken.bus = NULL;
    assert(lumi_leds_step(&leds, &broken) == LUMI_KEYS_INVALID);
    partial.write_byte = NULL;
    broken.bus = &partial;
    assert(lumi_leds_key(&leds, &broken, 0, 0) == LUMI_KEYS_INVALID);
    assert(lumi_leds_brightness(NULL, &env, 0, 0) == LUMI_KEYS_INVALID);
    lumi_leds_init(NULL);
    /* Before main's set-up there are no drivers. */
    lumi_leds_init(&leds);
    traced = 0;
    assert(lumi_leds_key(&leds, &env, 0, 0x00FFFFFFu) == LUMI_KEYS_UNSUPPORTED);
    assert(lumi_leds_step(&leds, &env) == LUMI_KEYS_UNSUPPORTED && leds.block[LUMI_LEDS_STEP] == 1);
    assert(lumi_leds_brightness(&leds, &env, 1, 1) == LUMI_KEYS_UNSUPPORTED && traced == 0);
}

int main(void)
{
    test_init();
    test_start();
    test_irq();
    test_frame();
    test_polled();
    test_key();
    test_brightness();
    test_null();
    puts("lumi_leds: ok");
    return 0;
}
