/* Stock's LED task (docs/STM32_CONTRACT.md section 24): task 4, 0x08023AD4,
 * with the refresh 0x0802B844 up to lumi_leds_brightness. Parts: the key
 * colours by mode (scale, piano, ...), idle dimming, the press fade and the
 * mode crossfade into lumi_midi_in's leds; the octave change's dim, slide and
 * restore, the USB and Nordic link overlays, the Block Config sweep and the
 * Nordic state sweep into the overlay buffer; the two LED words sent to the
 * Nordic (0x08022658); the overlay state object (0x0802C6E0) and its reset
 * after a Block Config load (0x0802C71C, lumi_lighting_ui).
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, L series):
 * - The scale mask table has 19 entries but config 22 indexes it by its low
 *   byte: the masks from 19 on are the flash after it, from 27 on the USB
 *   string and device descriptors among tables of USB register addresses,
 *   from 210 on the Block Config sweep's colours.
 * - A downward slide blends key 23 of the second row with the word after the
 *   copy, the caller's saved s16 (env->caller_s16), and key 23 of the first
 *   row with the second row's key 0 as already shifted.
 * - Each slide frame overwrites the saved row's black keys with their upper
 *   neighbours; the restore writes them back.
 * - The overlay animation phases step by 5 and wrap.
 * - The USB fade runs only above tick 3000, and lerps black to black.
 * - The overlay circle composites a pixel twice where its bands overlap.
 * - The key colours MIDI input stores (lumi_midi_out's key_colour) and the
 *   changed flag are never read.
 *
 * LUMI_KEYS_INVALID for a NULL pointer, with nothing done;
 * LUMI_KEYS_UNSUPPORTED from lumi_leds, which stops there.
 */
#ifndef LUMI_LIGHTING_H
#define LUMI_LIGHTING_H

#include "lumi_config.h"
#include "lumi_config_shared.h"
#include "lumi_leds.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_LIGHTING_KEYS 24
#define LUMI_LIGHTING_BLACK 10
#define LUMI_LIGHTING_UI 0x40

/* Stock flash 0x08030934..0x08030B33: the scale masks by config 22's low byte. */
#define LUMI_LIGHTING_MASKS 0x08030934u
#define LUMI_LIGHTING_MASK_COUNT 256
extern const uint16_t lumi_lighting_masks[LUMI_LIGHTING_MASK_COUNT];

/* Stock flash 0x08030AD8..0x08030CB3: the Block Config sweep. */
#define LUMI_LIGHTING_LOAD_SWEEP 0x08030AD8u
#define LUMI_LIGHTING_LOAD_SWEEP_COUNT 119
extern const uint32_t lumi_lighting_load_sweep[LUMI_LIGHTING_LOAD_SWEEP_COUNT];

/* Stock flash 0x08030CB4..0x08030D13 and 0x08031084..0x080310E3: the note
 * colours T and, from T + 12, mode 3's; T[0..23] and T[244..267]. */
#define LUMI_LIGHTING_COLOURS 0x08030CB4u
#define LUMI_LIGHTING_COLOURS_HIGH 0x08031084u
#define LUMI_LIGHTING_COLOUR_COUNT 24
extern const uint32_t lumi_lighting_colours[LUMI_LIGHTING_COLOUR_COUNT];
extern const uint32_t lumi_lighting_colours_high[LUMI_LIGHTING_COLOUR_COUNT];

/* Stock flash 0x08030D6C..0x08030F4B: the Nordic state sweep. */
#define LUMI_LIGHTING_LINK_SWEEP 0x08030D6Cu
#define LUMI_LIGHTING_LINK_SWEEP_COUNT 120
extern const uint32_t lumi_lighting_link_sweep[LUMI_LIGHTING_LINK_SWEEP_COUNT];

typedef struct {
    uint32_t sent_b, sent_a;        /* 0x2000C200, 0x2000C204: the Nordic words last sent */
    uint32_t saved[2 * LUMI_LIGHTING_KEYS]; /* 0x2000C208: the slide's two rows; an octave change saves the frame in the first */
    uint32_t black[LUMI_LIGHTING_BLACK];    /* 0x2000C2C8: the black keys' colours at the change, for the restore */
    uint8_t direction;              /* 0x2000C2F0: the octave went up */
    uint32_t time;                  /* 0x2000C2F4: the change's tick */
    uint8_t mode_byte;              /* 0x2000C2F8: the mode last drawn */
    uint32_t idle;                  /* 0x2000C2FC: the idle countdown */
    uint32_t dim;                   /* 0x2000C300: the idle dimming */
    uint8_t mode3;                  /* 0x2000C0A8: mode 3 drawn; the refresh then sets full brightness */
    uint8_t fade[LUMI_LIGHTING_KEYS];       /* 0x2000FB19: each key's release fade */
    uint32_t crossfade[LUMI_LIGHTING_KEYS]; /* 0x2000FB34: the colours a mode change fades from */
    uint32_t level;                 /* 0x2000FB94: the crossfade's */
    uint32_t previous, guard;       /* 0x2000FA44: the Nordic state last seen; 0x20001268 */
    uint32_t overlay[2 * LUMI_LIGHTING_KEYS]; /* 0x20010234 */
    uint32_t link;                  /* 0x20010468: 2 without a program, else 1 */
    uint8_t ui[LUMI_LIGHTING_UI];   /* 0x20011C68: the overlay state object, stock layout */
    uint32_t ui_guard;              /* 0x200110C4 */
} lumi_lighting;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    lumi_leds *leds;
    const lumi_leds_env *leds_env;  /* its frame: lumi_midi_in's leds, 0x2001036C */
    lumi_config_table *config;      /* settings by id (stock 0x080235CA, with its lookup memo) */
    const lumi_keys *keys;          /* each key's glide and pressure (record +0xC4, +0xA7) */
    lumi_queue *nordic;             /* stock 0x0802A364 */
    const uint8_t *key_note;        /* 0x2000FB01: lumi_midi_out's, LUMI_LIGHTING_KEYS bytes */
    uint32_t *notes;                /* 0x2000FB98: lumi_midi_out's 4 words; modes 2 to 4 clear them */
    uint8_t *repaint;               /* 0x20000060: lumi_vm's, zeroed */
    float *brightness;              /* 0x20000064: lumi_consumer's; 1.0 after mode 3 */
    uint32_t *activity;             /* 0x200012A8: lumi_midi_in's, the tick when the mode byte is 1 */
    uint8_t scale_leds;             /* 0x2000FB00: lumi_vm's; 0: no key colours */
    uint8_t state71;                /* 0x2000FA5A: lumi_midi_in's; 5: the frame as it is */
    uint8_t saving;                 /* 0x2000126F: lumi_midi_in's; no refresh while set */
    uint8_t mode;                   /* 0x20000062: lumi_midi_in's; 1: no brightness limit */
    uint32_t program;               /* 0x200036A4: lumi_vm's heap word, 0 without a program */
    uint32_t nordic_state;          /* 0x2001044C: lumi_buttons' button 0 word, its last queued edge */
    uint32_t usb_state;             /* 0x20010458: lumi_usb's */
    uint32_t usb_mode, usb_cluster; /* 0x2001045C, 0x20010460: lumi_midi_in's */
    uint32_t tick;                  /* 0x200102F8, ms */
    uint32_t caller_s16;            /* the bits of task 4's caller's s16: a downward slide reads them */
} lumi_lighting_env;

/* Stock's state before main: zeros. */
void lumi_lighting_init(lumi_lighting *lighting);

/* Stock 0x08023AD4, task 4. */
int lumi_lighting_task(lumi_lighting *lighting, const lumi_lighting_env *env);

/* Stock 0x0802C71C: the overlay state after a Block Config load (the boot
 * constructor's and the loader's): the octave, the overlay times and the
 * Block Config sweep from now. */
int lumi_lighting_ui(lumi_lighting *lighting, const lumi_lighting_env *env);

/* The same UI refresh on shared constructor/loader state. Reads the tick,
 * lazy UI guard, config singleton/value and USB words at their call-time
 * addresses; writes directly to that bus, preserving widths and order.
 * No typed module initializers or copy-back. Missing env/bus callbacks:
 * LUMI_KEYS_INVALID without effects. The defaults pointer is caller-bound. */
int lumi_lighting_ui_shared(const lumi_config_shared_env *env);

/* Stock 0x0802C6E0 as the button edge calls it (lumi_buttons): the overlay
 * state object, zeroed on its first use; nothing else. */
int lumi_lighting_overlay(lumi_lighting *lighting);

#ifdef __cplusplus
}
#endif

#endif
