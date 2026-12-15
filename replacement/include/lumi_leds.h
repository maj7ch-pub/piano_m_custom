/* Stock's LED drivers (docs/STM32_CONTRACT.md section 24): the LED block of
 * driver objects, the brightness curve table, I2C1 with DMA1 stream 7. Parts:
 * the constructors (lumi_leds_init), main's set-up and chip probe
 * (lumi_leds_start), the stream 7 interrupt (lumi_leds_irq), task 1
 * (lumi_leds_task), the frame step machine (lumi_leds_step), one key's colour
 * (lumi_leds_key) and the end of the LED task's refresh (lumi_leds_brightness).
 * lumi_midi_in's 0x52 command uses lumi_leds_key, lumi_leds_step and
 * lumi_leds_task; the LED task (lumi_lighting) the last three.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, L series):
 * - The probe repeats without bound until a chip answers, in the order 0x28,
 *   0x35, 0x34, 0x30. 0x33 and 0x37 are never probed. Configurations 3 and 4
 *   take their middle driver pointer from a failed probe's 0.
 * - A failed address phase leaves the bus without a STOP.
 * - The brightness ceiling is divided by 0: a positive ceiling means none, 0
 *   or a negative one dark.
 * - The colour sums are cleared by the refresh that fills them; nothing reads
 *   them.
 *
 * The block keeps stock's byte layout: driver objects whose first word names
 * their class by stock's vtable address, and the three driver pointers as bus
 * addresses (env->address plus the object's offset). A driver pointer that
 * names no object (stock before main's set-up): LUMI_KEYS_UNSUPPORTED, which
 * stops there. LUMI_KEYS_INVALID for a NULL pointer, with nothing done.
 */
#ifndef LUMI_LEDS_H
#define LUMI_LEDS_H

#include "lumi_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_LEDS_I2C1 0x40005400u
#define LUMI_LEDS_DMA1 0x40026000u
#define LUMI_LEDS_NVIC_ICPR1 0xE000E284u
#define LUMI_LEDS_NVIC_ISER1 0xE000E104u
#define LUMI_LEDS_NVIC_IPR47 0xE000E42Fu /* stream 7's priority byte */
#define LUMI_LEDS_KEYS 24
#define LUMI_LEDS_FRAME 48 /* lumi_midi_in's leds words */

/* The block, stock 0x200013EC, and its fields. */
#define LUMI_LEDS_ADDRESS 0x200013ECu
#define LUMI_LEDS_BLOCK_SIZE 0x360
#define LUMI_LEDS_CONFIGURATION 0x000 /* byte: 5 until a chip answers, then 0, 1, 3 or 4 */
#define LUMI_LEDS_DRIVERS 0x33C       /* words: the drivers of steps 0, 2 and 1 */
#define LUMI_LEDS_SUMS 0x348          /* words: red, green, blue sums */
#define LUMI_LEDS_CEILING 0x354       /* float */
#define LUMI_LEDS_LEVEL 0x358         /* byte: the second bank's level */
#define LUMI_LEDS_BRIGHTNESS 0x359    /* byte */
#define LUMI_LEDS_SECOND 0x35A        /* byte: write the second banks first */
#define LUMI_LEDS_STEP 0x35B          /* byte */
#define LUMI_LEDS_LATCHED 0x35C       /* byte: the last frame is latched */

#define LUMI_LEDS_CURVE 1024

/* Stock flash 0x08030D4A..0x08030D69: the key channel tables. */
#define LUMI_LEDS_CHANNELS 0x08030D4Au
#define LUMI_LEDS_CHANNELS_SIZE 32
extern const uint8_t lumi_leds_channels[LUMI_LEDS_CHANNELS_SIZE];

/* Stock flash 0x08031A74..0x08031AC7: the curve's 21 points, as float bits. */
#define LUMI_LEDS_POINTS 0x08031A74u
#define LUMI_LEDS_POINT_COUNT 21
extern const uint32_t lumi_leds_points[LUMI_LEDS_POINT_COUNT];

/* Every register access: 32-bit, but the priority byte. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*write_byte)(void *context, uint32_t address, uint8_t value);
} lumi_leds_bus;

typedef struct {
    uint8_t block[LUMI_LEDS_BLOCK_SIZE]; /* 0x200013EC, stock layout */
    uint16_t curve[LUMI_LEDS_CURVE];     /* 0x200110D0 */
    uint8_t done;                        /* 0x2000FAFC: a transfer completed */
} lumi_leds;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    uint32_t address; /* the block's bus address: DMA sources and driver pointers */
    uint32_t *frame;  /* lumi_midi_in's leds, 0x2001036C: main's set-up zeroes it */
    const lumi_leds_bus *bus;
} lumi_leds_env;

/* Stock's state before main: zeros, then the constructors' curve table
 * (0x0802F998..0x0802F9EE) and block (0x0802F9E2..0x0802FB8E). */
void lumi_leds_init(lumi_leds *leds);

/* Stock main's LED part, 0x08020826..0x08020ADE: the frame zeroed, I2C1,
 * DMA1 stream 7 and its interrupt set up, the probe, then each driver's
 * set-up and every key channel at 0. */
int lumi_leds_start(lumi_leds *leds, const lumi_leds_env *env);

/* Stock 0x0802155C: DMA1 stream 7's interrupt (vector 63). */
int lumi_leds_irq(lumi_leds *leds, const lumi_leds_env *env);

/* Stock 0x08022544, task 1: after a transfer and TxE, STOP and the next step. */
int lumi_leds_task(lumi_leds *leds, const lumi_leds_env *env);

/* Stock 0x0802B788: start the next transfer of the frame, or latch it. */
int lumi_leds_step(lumi_leds *leds, const lumi_leds_env *env);

/* Stock 0x0802B45C: key's colour (0x00RRGGBB, the top byte ignored) into its
 * driver's channels. Key 24 changes only the sums and the second-bank flag. */
int lumi_leds_key(lumi_leds *leds, const lumi_leds_env *env, uint8_t key, uint32_t rgb);

/* Stock 0x0802B844 from 0x0802B8C6 on: the sums cleared, the brightness
 * stored, then, when limit (stock: 0x20000062 is not 1), the second banks
 * scaled to it under the ceiling; then lumi_leds_step. Stock calls 0x08024638
 * between the stores and the step when limit is 0; callers do that first. */
int lumi_leds_brightness(lumi_leds *leds, const lumi_leds_env *env, uint8_t brightness, int limit);

#ifdef __cplusplus
}
#endif

#endif
