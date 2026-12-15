#include "lumi_checks.h"
#include "lumi_fix.h"
#include "lumi_lighting.h"

#include <stddef.h>

#include "lumi_argb.h"
#include "lumi_f32.h"

#define KEYS LUMI_LIGHTING_KEYS
#define CELLS (2 * KEYS)     /* the overlay and the slide: 24 x 2, index 24 y + x */
#define BLACK_KEYS 0x54A54Au /* keys 1, 3, 6, 8, 10, 13, 15, 18, 20, 22 */
#define DARK 0xFF000000u
#define HIGH ((LUMI_LIGHTING_COLOURS_HIGH - LUMI_LIGHTING_COLOURS) / 4u) /* T index 244 */

/* The overlay state object, stock 0x20011C68: each overlay part's times and
 * phase, and whether it drew. */
#define STATE_START 0x00 /* words: the Nordic state sweep's window */
#define STATE_END 0x04
#define STATE_ON 0x08
#define LOAD_START 0x14  /* words: the Block Config sweep's */
#define LOAD_END 0x18
#define LOAD_ON 0x1C
#define FADE_START 0x20  /* word: the USB fade's */
#define FADE_ON 0x24
#define FADE_USB 0x25    /* byte: USB was up at the last call */
#define LINK_TIME 0x28   /* word, then bytes: the circle without a program */
#define LINK_PHASE 0x2C
#define LINK_ON 0x2D
#define USB_TIME 0x30    /* the circle in USB mode 2 */
#define USB_PHASE 0x34
#define USB_ON 0x35
#define OCTAVE 0x38      /* word: config 4 as last seen */
#define OCTAVE_ON 0x3C

#define SCALES 19u /* the table's own entries; the rest is the flash after it */

const uint16_t lumi_lighting_masks[LUMI_LIGHTING_MASK_COUNT] = {
    0x0AB5u, 0x05ADu, 0x09ADu, 0x04A5u, 0x0295u, 0x04A9u, 0x04E9u, 0x06ADu, 0x05ABu, 0x0AD5u, 0x06B5u, 0x056Bu,
    0x0555u, 0x0B6Du, 0x0575u, 0x08D1u, 0x08B1u, 0x057Bu, 0x0FFFu, 0x0000u, 0x0101u, 0x0000u, 0x0000u, 0x0101u,
    0x0101u, 0x0101u, 0x0001u, 0x0314u, 0x0052u, 0x004Fu, 0x004Cu, 0x0049u, 0x0020u, 0x004Cu, 0x0074u, 0x0064u,
    0x002Eu, 0x0321u, 0x004Cu, 0x0055u, 0x004Du, 0x0049u, 0x0020u, 0x004Bu, 0x0065u, 0x0079u, 0x0073u, 0x0020u,
    0x0042u, 0x004Cu, 0x004Fu, 0x0043u, 0x004Bu, 0x0020u, 0x0908u, 0x4004u, 0x0918u, 0x4004u, 0x0910u, 0x4004u,
    0x0900u, 0x4004u, 0x1000u, 0x4004u, 0x0001u, 0x0000u, 0x0928u, 0x4004u, 0x0938u, 0x4004u, 0x0930u, 0x4004u,
    0x0920u, 0x4004u, 0x2000u, 0x4004u, 0x0001u, 0x0000u, 0x0948u, 0x4004u, 0x0958u, 0x4004u, 0x0950u, 0x4004u,
    0x0940u, 0x4004u, 0x3000u, 0x4004u, 0x0001u, 0x0000u, 0x0968u, 0x4004u, 0x0978u, 0x4004u, 0x0970u, 0x4004u,
    0x0960u, 0x4004u, 0x4000u, 0x4004u, 0x0001u, 0x0000u, 0x0B08u, 0x4004u, 0x0918u, 0x4004u, 0x0B10u, 0x4004u,
    0x0B00u, 0x4004u, 0x1000u, 0x4004u, 0x0000u, 0x0000u, 0x0B28u, 0x4004u, 0x0938u, 0x4004u, 0x0B30u, 0x4004u,
    0x0B20u, 0x4004u, 0x1000u, 0x4004u, 0x0000u, 0x0000u, 0x0B48u, 0x4004u, 0x0958u, 0x4004u, 0x0B50u, 0x4004u,
    0x0B40u, 0x4004u, 0x1000u, 0x4004u, 0x0000u, 0x0000u, 0x0B68u, 0x4004u, 0x0978u, 0x4004u, 0x0B70u, 0x4004u,
    0x0B60u, 0x4004u, 0x1000u, 0x4004u, 0x0000u, 0x0000u, 0x032Bu, 0x0052u, 0x004Fu, 0x004Cu, 0x0049u, 0x0020u,
    0x004Cu, 0x0055u, 0x004Du, 0x0049u, 0x0020u, 0x004Bu, 0x0065u, 0x0079u, 0x0073u, 0x0020u, 0x0042u, 0x004Cu,
    0x004Fu, 0x0043u, 0x004Bu, 0x0020u, 0x0112u, 0x0110u, 0x0000u, 0x4000u, 0x2AF4u, 0x0E00u, 0x0000u, 0x0201u,
    0x0100u, 0x0304u, 0x0409u, 0x0000u, 0x0B28u, 0x4004u, 0x0938u, 0x4004u, 0x0B30u, 0x4004u, 0x0B20u, 0x4004u,
    0x1000u, 0x4004u, 0x0000u, 0x0000u, 0x0948u, 0x4004u, 0x0958u, 0x4004u, 0x0950u, 0x4004u, 0x0940u, 0x4004u,
    0x3000u, 0x4004u, 0x0001u, 0x0000u, 0x0000u, 0xFF00u, 0x0000u, 0xFF0Au, 0x0000u, 0xFF15u, 0x0000u, 0xFF1Fu,
    0x0000u, 0xFF2Au, 0x0000u, 0xFF35u, 0x0000u, 0xFF3Fu, 0x0000u, 0xFF4Au, 0x0000u, 0xFF55u, 0x0000u, 0xFF5Fu,
    0x0000u, 0xFF6Au, 0x0000u, 0xFF74u, 0x0000u, 0xFF7Fu, 0x0000u, 0xFF8Au, 0x0000u, 0xFF94u, 0x0000u, 0xFF9Fu,
    0x0000u, 0xFFAAu, 0x0000u, 0xFFB4u, 0x0000u, 0xFFBFu, 0x0000u, 0xFFC9u, 0x0000u, 0xFFD4u, 0x0000u, 0xFFDFu,
    0x0000u, 0xFFE9u, 0x0000u, 0xFFF4u,
};

const uint32_t lumi_lighting_load_sweep[LUMI_LIGHTING_LOAD_SWEEP_COUNT] = {
    0xFF0A0000u, 0xFF150000u, 0xFF1F0000u, 0xFF2A0000u, 0xFF350000u, 0xFF3F0000u, 0xFF4A0000u, 0xFF550000u,
    0xFF5F0000u, 0xFF6A0000u, 0xFF740000u, 0xFF7F0000u, 0xFF8A0000u, 0xFF940000u, 0xFF9F0000u, 0xFFAA0000u,
    0xFFB40000u, 0xFFBF0000u, 0xFFC90000u, 0xFFD40000u, 0xFFDF0000u, 0xFFE90000u, 0xFFF40000u, 0xFFFF0000u,
    0xFFFF0B00u, 0xFFFF1500u, 0xFFFF2000u, 0xFFFF2B00u, 0xFFFF3500u, 0xFFFF4000u, 0xFFFF4A00u, 0xFFFF5500u,
    0xFFFF6000u, 0xFFFF6A00u, 0xFFFF7500u, 0xFFFF8000u, 0xFFFF8A00u, 0xFFFF9500u, 0xFFFF9F00u, 0xFFFFAA00u,
    0xFFFFB500u, 0xFFFFBF00u, 0xFFFFCA00u, 0xFFFFD500u, 0xFFFFDF00u, 0xFFFFEA00u, 0xFFFFF400u, 0xFFFFFF00u,
    0xFFDFFF00u, 0xFFBFFF00u, 0xFF9FFF00u, 0xFF7FFF00u, 0xFF60FF00u, 0xFF40FF00u, 0xFF20FF00u, 0xFF00FF00u,
    0xFF00FF20u, 0xFF00FF40u, 0xFF00FF60u, 0xFF00FF80u, 0xFF00FF9Fu, 0xFF00FFBFu, 0xFF00FFDFu, 0xFF00FFFFu,
    0xFF00DFFFu, 0xFF00BFFFu, 0xFF009FFFu, 0xFF007FFFu, 0xFF0060FFu, 0xFF0040FFu, 0xFF0020FFu, 0xFF0000FFu,
    0xFF0500FFu, 0xFF0B00FFu, 0xFF1000FFu, 0xFF1500FFu, 0xFF1B00FFu, 0xFF2000FFu, 0xFF2500FFu, 0xFF2B00FFu,
    0xFF3000FFu, 0xFF3500FFu, 0xFF3B00FFu, 0xFF4000FFu, 0xFF4500FFu, 0xFF4B00FFu, 0xFF5000FFu, 0xFF5500FFu,
    0xFF5B00FFu, 0xFF6000FFu, 0xFF6500FFu, 0xFF6B00FFu, 0xFF7000FFu, 0xFF7500FFu, 0xFF7B00FFu, 0xFF8000FFu,
    0xFF7A00F4u, 0xFF7500E9u, 0xFF7000DFu, 0xFF6A00D4u, 0xFF6500C9u, 0xFF6000BFu, 0xFF5A00B4u, 0xFF5500AAu,
    0xFF50009Fu, 0xFF4A0094u, 0xFF45008Au, 0xFF40007Fu, 0xFF3A0074u, 0xFF35006Au, 0xFF30005Fu, 0xFF2A0055u,
    0xFF25004Au, 0xFF20003Fu, 0xFF1A0035u, 0xFF15002Au, 0xFF10001Fu, 0xFF0A0015u, 0xFF05000Au,
};

const uint32_t lumi_lighting_colours[LUMI_LIGHTING_COLOUR_COUNT] = {
    0xFFFF1E54u, 0xFFF05450u, 0xFFFF8C1Eu, 0xFFE9AD02u, 0xFFDFCC06u, 0xFF88E600u, 0xFF00F050u, 0xFF46C4FFu,
    0xFF0092FFu, 0xFF320AFFu, 0xFF5F1EFFu, 0xFF9B00E0u, 0xFFFC5385u, 0xFFFD895Cu, 0xFFFDA53Eu, 0xFFFEC742u,
    0xFFFEF442u, 0xFF67FC8Bu, 0xFF3CFEF4u, 0xFF32D5E5u, 0xFF3ABBFCu, 0xFF6072FBu, 0xFF6042FBu, 0xFF9C4AE7u,
};

const uint32_t lumi_lighting_colours_high[LUMI_LIGHTING_COLOUR_COUNT] = {
    0x6B636F6Cu, 0x2F726142u, 0x6B006976u, 0x74537965u, 0x656B6972u, 0x6969762Fu, 0x656B0069u, 0x65725079u,
    0x762F7373u, 0x00696969u, 0x4D79656Bu, 0x2F65766Fu, 0x69696976u, 0x79656B00u, 0x7466694Cu, 0x6969762Fu,
    0x61680069u, 0x656C646Eu, 0x2F4E5052u, 0x69696276u, 0x68006969u, 0x6C646E61u, 0x6E6F4365u, 0x43676966u,
};

const uint32_t lumi_lighting_link_sweep[LUMI_LIGHTING_LINK_SWEEP_COUNT] = {
    0x00000000u, 0x0A0A0000u, 0x15150000u, 0x1F1F0000u, 0x2A2A0000u, 0x35350000u, 0x3F3F0000u, 0x4A4A0000u,
    0x55550000u, 0x5F5F0000u, 0x6A6A0000u, 0x74740000u, 0x7F7F0000u, 0x8A8A0000u, 0x94940000u, 0x9F9F0000u,
    0xAAAA0000u, 0xB4B40000u, 0xBFBF0000u, 0xC9C90000u, 0xD4D40000u, 0xDFDF0000u, 0xE9E90000u, 0xF4F40000u,
    0xFFFF0000u, 0xFFFF0B00u, 0xFFFF1500u, 0xFFFF2000u, 0xFFFF2B00u, 0xFFFF3500u, 0xFFFF4000u, 0xFFFF4A00u,
    0xFFFF5500u, 0xFFFF6000u, 0xFFFF6A00u, 0xFFFF7500u, 0xFFFF8000u, 0xFFFF8A00u, 0xFFFF9500u, 0xFFFF9F00u,
    0xFFFFAA00u, 0xFFFFB500u, 0xFFFFBF00u, 0xFFFFCA00u, 0xFFFFD500u, 0xFFFFDF00u, 0xFFFFEA00u, 0xFFFFF400u,
    0xFFFFFF00u, 0xFFDFFF00u, 0xFFBFFF00u, 0xFF9FFF00u, 0xFF7FFF00u, 0xFF60FF00u, 0xFF40FF00u, 0xFF20FF00u,
    0xFF00FF00u, 0xFF00FF20u, 0xFF00FF40u, 0xFF00FF60u, 0xFF00FF80u, 0xFF00FF9Fu, 0xFF00FFBFu, 0xFF00FFDFu,
    0xFF00FFFFu, 0xFF00DFFFu, 0xFF00BFFFu, 0xFF009FFFu, 0xFF007FFFu, 0xFF0060FFu, 0xFF0040FFu, 0xFF0020FFu,
    0xFF0000FFu, 0xFF0500FFu, 0xFF0B00FFu, 0xFF1000FFu, 0xFF1500FFu, 0xFF1B00FFu, 0xFF2000FFu, 0xFF2500FFu,
    0xFF2B00FFu, 0xFF3000FFu, 0xFF3500FFu, 0xFF3B00FFu, 0xFF4000FFu, 0xFF4500FFu, 0xFF4B00FFu, 0xFF5000FFu,
    0xFF5500FFu, 0xFF5B00FFu, 0xFF6000FFu, 0xFF6500FFu, 0xFF6B00FFu, 0xFF7000FFu, 0xFF7500FFu, 0xFF7B00FFu,
    0xFF8000FFu, 0xFF7A00F4u, 0xFF7500E9u, 0xFF7000DFu, 0xFF6A00D4u, 0xFF6500C9u, 0xFF6000BFu, 0xFF5A00B4u,
    0xFF5500AAu, 0xFF50009Fu, 0xFF4A0094u, 0xFF45008Au, 0xFF40007Fu, 0xFF3A0074u, 0xFF35006Au, 0xFF30005Fu,
    0xFF2A0055u, 0xFF25004Au, 0xFF20003Fu, 0xFF1A0035u, 0xFF15002Au, 0xFF10001Fu, 0xFF0A0015u, 0xFF05000Au,
};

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

static int32_t as_signed(uint32_t value)
{
    return value < 0x80000000u ? (int32_t)value : -(int32_t)~value - 1;
}

/* Register-specified shifts: the amount's low byte, 0 from 32 on. Stock's
 * right shift is an ASR of a halfword, so this LSR. */
static uint32_t shift_left(uint32_t value, uint32_t amount)
{
    amount &= 0xFFu;
    return amount < 32 ? value << amount : 0;
}

static uint32_t shift_right(uint32_t value, uint32_t amount)
{
    amount &= 0xFFu;
    return amount < 32 ? value >> amount : 0;
}

/* T: notes are 0..11 or, from a negative remainder, 245..255, so T's
 * indexes are 0..23 and 244..267. */
static uint32_t colour(uint32_t index)
{
    return index < LUMI_LIGHTING_COLOUR_COUNT ? lumi_lighting_colours[index] : lumi_lighting_colours_high[index - HIGH];
}

static __attribute__((unused)) int usable(const lumi_lighting *lighting, const lumi_lighting_env *env)
{
    return lighting != NULL && env != NULL && env->leds != NULL && env->leds_env != NULL &&
           env->leds_env->frame != NULL && env->config != NULL && env->keys != NULL && env->nordic != NULL &&
           env->key_note != NULL && env->notes != NULL && env->repaint != NULL && env->brightness != NULL &&
           env->activity != NULL;
}

static int32_t setting(const lumi_lighting_env *env, uint32_t id)
{
    return lumi_config_table_value(env->config, id);
}

/* Stock 0x080235E4: config 20, at most 3. */
static uint32_t slot(const lumi_lighting_env *env)
{
    uint32_t m = (uint8_t)setting(env, 20);

    return m > 3 ? 3 : m;
}

/* USB mode 1, or the USB or cluster state 1. */
static uint8_t connected(const lumi_lighting_env *env)
{
    return (uint8_t)(env->usb_mode == 1 || env->usb_state == 1 || env->usb_cluster == 1);
}

/* Stock 0x0802C6E0: the overlay state object, zeroed on first use but for
 * its word +0x10. */
static uint8_t *ui(lumi_lighting *l)
{
    unsigned int i;

    if (!(l->ui_guard & 1u)) {
        for (i = 0; i < LUMI_LIGHTING_UI; ++i)
            if (i < 0x10 || i >= 0x14)
                l->ui[i] = 0;
        l->ui_guard = 1;
    }
    return l->ui;
}

/* Stock 0x0802206A: each colour channel times f, at most 255; alpha kept. */
static uint32_t scale(uint32_t c, float f)
{
    uint32_t out = c & 0xFF000000u, y;
    unsigned int shift;

    for (shift = 0; shift < 24; shift += 8) {
        y = lumi_vcvt_u32(lumi_vfp_mul((float)(int32_t)(c >> shift & 0xFFu), f));
        out |= (y > 255 ? 255 : y) << shift;
    }
    return out;
}

/* Stock 0x080220D4: the white keys from..to-1 of the saved row, scaled into
 * the overlay. */
static void scale_white(lumi_lighting *l, uint32_t from, uint32_t to, float f)
{
    uint32_t k;

    for (k = from; k != to; ++k)
        if (!(BLACK_KEYS >> k & 1u))
            l->overlay[k] = scale(l->saved[k], f);
}

/* Stock 0x0802211C: the black keys. */
static void scale_black(lumi_lighting *l, float f)
{
    uint32_t k;

    for (k = 1; k < KEYS; ++k)
        if (BLACK_KEYS >> k & 1u)
            l->overlay[k] = scale(l->saved[k], f);
}

/* Stock 0x0802B240: a pressed or fading key's colour in modes 0, 1, 3 and 4:
 * white towards the note's colour by pressure (mode 3 the other way), then
 * towards the next note's by the glide. */
static uint32_t press_colour(const lumi_lighting_env *env, float h, uint32_t mode, uint32_t note, uint32_t c,
                             uint8_t e)
{
    int glide, pressure;
    uint32_t t = (uint32_t)e << 1 & 0xFEu, v, n;

    glide = setting(env, (uint8_t)(0x66u + 7u * slot(env))) != 0; /* 0x08024584 */
    pressure = setting(env, (uint8_t)(0x67u + 7u * slot(env))) != 0; /* 0x080245A6 */
    if (mode <= 1 || mode == 4)
        v = pressure ? lumi_argb_lerp(0xFFFFFFFFu, colour(note), t) : 0xFFFFFFFFu;
    else if (mode == 3)
        v = pressure ? lumi_argb_lerp(colour(note), 0xFFFFFFFFu, t) : colour(note);
    else
        return c;
    if (!glide)
        return v;
    if (!(h < 0.0f))
        n = note <= 10 ? note + 1 : 0;
    else
        n = note == 0 ? 11 : (uint8_t)(note - 1);
    return lumi_argb_lerp(v, colour(n), (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(lumi_abs(h), 255.0f)));
}

typedef uint32_t __attribute__((may_alias, aligned(1))) note_word;

/* A key's note sounds, or one of lumi_midi_out's notes is held: a byte of key_note below
 * 0x80 is one whose top bit is clear, which four at a time is not all of 0x80808080. */
static int sounding(const lumi_lighting_env *env)
{
    unsigned int i;

    _Static_assert(KEYS % 4 == 0, "key_note read a word at a time");
    for (i = 0; i < KEYS; i += 4)
        if ((*(const note_word *)(env->key_note + i) & 0x80808080u) != 0x80808080u)
            return 1;
    for (i = 0; i < 4; ++i)
        if (env->notes[i] != 0)
            return 1;
    return 0;
}

/* Modes 0 and 1: while nothing sounds the keys count down, then dim. */
static uint32_t idle_dim(lumi_lighting *l, const lumi_lighting_env *env, uint32_t k, uint32_t c)
{
    uint32_t v;
    int darken = 1;

    if (sounding(env)) {
        l->idle = 0x120;
        v = l->dim + 4;
        l->dim = v > 0x34 ? 0x34 : v;
        darken = env->key_note[k] == 0xFF;
    } else if (l->idle != 0) {
        --l->idle;
    } else if (l->dim <= 2) {
        l->dim = 0;
        darken = 0;
    } else {
        l->dim -= 2;
    }
    return darken && c != 0 ? lumi_argb_blend(c, l->dim << 24) : c;
}

/* Task 4 part C: each key's colour by mode, dimmed when idle, the press
 * colour and its fade, the crossfade from the last mode; into the frame. */
static void key_colours(lumi_lighting *l, const lumi_lighting_env *env)
{
    uint32_t q, root, t, mask, off, a, b, mode, level, k, note, bit, c, x;
    const lumi_key_state *key;
    unsigned int i;
    int dim;

    q = (uint32_t)setting(env, 0x16);
    root = (uint8_t)setting(env, 0x1B);
    /* LUMI_FIX_LED_L10: a scale past the 19 masks is the last, chromatic. */
    t = lumi_lighting_masks[LUMI_FIX_LED_L10 && (uint8_t)q >= SCALES ? SCALES - 1 : (uint8_t)q];
    mask = (uint16_t)((shift_left(t, root) & 0xFFFu) | shift_right(t, 12u - root));
    off = (uint32_t)setting(env, 5);
    a = (uint32_t)setting(env, 0x22);
    b = (uint32_t)setting(env, 0x23);
    mode = (uint8_t)setting(env, (uint8_t)(7u * slot(env) + 0x64u));
    if (l->mode_byte != mode) {
        l->mode_byte = (uint8_t)mode;
        l->level = 0xFF;
    }
    level = l->level;
    for (k = 0; k < KEYS; ++k) {
        note = (uint8_t)(as_signed(off + 12u + k) % 12);
        key = &env->keys->key[k];
        bit = mask & shift_left(1, note);
        dim = 0;
        switch (mode) {
        case 1:
            c = bit != 0 ? (root == note ? b : a) : 0;
            dim = 1;
            break;
        case 2:
            c = 0u - (0xAB5u >> k % 12 & 1u);
            break;
        case 3:
            c = scale(colour(12u + note), 0.0625f);
            l->mode3 = 1;
            break;
        case 4:
            c = bit != 0 ? colour(note) : 0;
            break;
        default:
            c = root == note ? colour(root) : bit != 0 ? 0xFFFFFFFFu : 0;
            dim = mode == 0;
            break;
        }
        if (dim) {
            c = idle_dim(l, env, k, c);
        } else {
            for (i = 0; i < 4; ++i)
                env->notes[i] = 0;
        }
        if (env->key_note[k] != 0xFF) {
            l->fade[k] = 0xFF;
            c = press_colour(env, key->glide, mode, note, c, key->pressure);
        } else if (l->fade[k] != 0) {
            x = press_colour(env, key->glide, mode, note, c, key->pressure);
            l->fade[k] = (uint8_t)(l->fade[k] > 0x4C ? l->fade[k] - 0x4C : 0);
            c = lumi_argb_lerp(c, x, l->fade[k]);
        }
        if (level != 0)
            c = lumi_argb_lerp(c, l->crossfade[k], level & 0xFFu);
        else
            l->crossfade[k] = c;
        env->leds_env->frame[k] = c;
    }
    l->level = (level < 0x2D ? 0x2D : level) - 0x2D;
}

/* Stock 0x08024118..0x080243A8: the saved rows slid by s keys (fractions
 * blended with the neighbour), over the overlay. The copy's word 48 is the
 * caller's s16. */
static void slide(lumi_lighting *l, const lumi_lighting_env *env, uint32_t dt)
{
    uint32_t s[CELLS + 1], c, under, over, u;
    int32_t i, r, n, a, e, lo, hi;
    float x, ip, f;
    uint32_t k, j;

    scale_white(l, 0, KEYS, 0.05f);
    x = lumi_vfp_add(lumi_vfp_div(lumi_vfp_mul(lumi_vfp_sub((float)(int32_t)dt, 50.0f), 12.0f), 300.0f), 0.0f);
    x = l->direction != 0 ? lumi_vfp_sub(12.0f, x) : lumi_vfp_sub(x, 12.0f);
    for (k = 1; k < KEYS - 1; ++k)
        if (BLACK_KEYS >> k & 1u)
            l->saved[k] = l->saved[k + 1];
    for (k = 0; k < CELLS; ++k)
        s[k] = l->saved[k];
    s[CELLS] = env->caller_s16;
    ip = (float)(int32_t)x; /* modff, |x| <= 12 */
    f = lumi_vfp_sub(x, ip);
    if (x < 0.0f) {
        n = -lumi_vfp_i32(ip);
        for (i = n; i < KEYS; ++i)
            for (r = 0; r < 2; ++r) {
                c = s[KEYS * r + i];
                if (f < 0.0f) {
                    a = lumi_vfp_i32(lumi_vfp_mul(f, 255.0f));
                    under = (c & 0xFFFFFFu) | (uint32_t)(a + 255) << 24;
                    over = (s[KEYS * r + i + 1] & 0xFFFFFFu) | (uint32_t)(-a) << 24;
                    c = (lumi_argb_blend(under, over) & 0xFFFFFFu) | (c & 0xFF000000u);
                }
                s[KEYS * r + i - n] = c;
            }
        e = lumi_vfp_i32(-ip) + KEYS - n;
        lo = KEYS - n < 0 ? 0 : KEYS - n;
        hi = e >= KEYS ? KEYS : e;
        for (r = 0; r < 2; ++r)
            for (i = lo; i < hi; ++i)
                s[KEYS * r + i] = 0;
    } else if (x > 0.0f) {
        n = lumi_vfp_i32(ip);
        for (i = KEYS - 1 - n; i >= 0; --i)
            for (r = 1; r >= 0; --r) {
                c = s[KEYS * r + i];
                if (f > 0.0f) {
                    u = lumi_vcvt_u32(lumi_vfp_mul(f, 255.0f));
                    under = (c & 0xFFFFFFu) | (255u - u) << 24;
                    over = i == 0 ? 0 : (s[KEYS * r + i - 1] & 0xFFFFFFu) | u << 24;
                    c = (lumi_argb_blend(under, over) & 0xFFFFFFu) | (c & 0xFF000000u);
                }
                s[KEYS * r + i + n] = c;
            }
        hi = n > KEYS ? KEYS : n;
        for (r = 0; r < 2; ++r)
            for (i = 0; i < hi; ++i)
                s[KEYS * r + i] = 0;
    }
    for (k = 0; k < CELLS; ++k)
        l->overlay[k] = lumi_argb_blend(l->overlay[k], s[k]);
    /* Stock's black keys are black with the alpha of the saved word, by now the upper
     * neighbour's: under an unlit white key a lit black key shows at full through the slide,
     * between its fade out and its fade in. LUMI_FIX_LED_L13: its own alpha where that is
     * the higher, so it is dark as the others are. */
    if (LUMI_FIX_LED_L13) {
        for (j = 0, k = 1; k < KEYS; ++k)
            if (BLACK_KEYS >> k & 1u) {
                c = l->black[j++]; /* the higher word has the higher alpha, or the same */
                l->overlay[k] = (c > l->saved[k] ? c : l->saved[k]) & 0xFF000000u;
            }
    } else {
        scale_black(l, 0.0f);
    }
}

/* Task 4 part D after the overlay is cleared: an octave change saves the
 * frame; then for 50 ticks one half's white keys dim and the black keys fade,
 * for 300 the slide, for 50 the black keys come back. */
static void octave_change(lumi_lighting *l, const lumi_lighting_env *env, uint8_t *o, uint32_t t)
{
    const uint32_t *frame = env->leds_env->frame;
    uint32_t n, old, dt, k, j, v;
    float a, b;

    n = (uint32_t)setting(env, 4);
    old = load32(o + OCTAVE);
    if (n != old) {
        l->time = t;
        l->direction = (uint8_t)(as_signed(n) > as_signed(old));
        for (k = 0; k < KEYS; ++k)
            l->saved[k] = frame[k];
        for (j = 0, k = 1; k < KEYS; ++k)
            if (BLACK_KEYS >> k & 1u)
                l->black[j++] = frame[k];
        store32(o + OCTAVE, n);
        o[OCTAVE_ON] = 0;
        return;
    }
    dt = t - l->time;
    if (dt < 50) {
        a = lumi_vfp_sub(1.0f, lumi_vfp_add(lumi_vfp_div(lumi_vfp_mul((float)(int32_t)dt, 0.95f), 50.0f), 0.0f));
        b = lumi_vfp_sub(1.0f, lumi_vfp_add(lumi_vfp_div((float)(int32_t)dt, 50.0f), 0.0f));
        if (l->direction != 0)
            scale_white(l, 0, 12, a);
        else
            scale_white(l, 12, KEYS, a);
        scale_black(l, b);
    } else if (dt < 350) {
        slide(l, env, dt);
    } else if (dt < 400) {
        for (j = 0, k = 1; k < KEYS; ++k)
            if (BLACK_KEYS >> k & 1u) {
                v = l->black[j++];
                l->overlay[k] = v;
                l->saved[k] = v;
            }
        scale_black(l, lumi_vfp_add(lumi_vfp_div(lumi_vfp_sub((float)(int32_t)dt, 350.0f), 50.0f), 0.0f));
    } else {
        o[OCTAVE_ON] = 0;
        return;
    }
    o[OCTAVE_ON] = 1;
}

typedef struct {
    uint32_t *buf, colour;
    float x, y, radius, edge;
    uint8_t fill, inner;
} circle;

/* Stock 0x080236F0: c over the pixel. */
static void blend_pixel(uint32_t *buf, uint32_t c, int32_t x, int32_t y)
{
    uint32_t *p = &buf[KEYS * y + x];

    *p = lumi_argb_blend(*p, c);
}

/* Stock 0x08023804. */
static void blend_rect(uint32_t *buf, uint32_t c, int32_t x0, int32_t y0, int32_t w, int32_t h)
{
    int32_t x1 = as_signed((uint32_t)x0 + (uint32_t)w), y1 = as_signed((uint32_t)y0 + (uint32_t)h), x, y;

    if (x1 > KEYS)
        x1 = KEYS;
    if (y1 > 2)
        y1 = 2;
    for (y = y0 < 0 ? 0 : y0; y < y1; ++y)
        for (x = x0 < 0 ? 0 : x0; x < x1; ++x)
            blend_pixel(buf, c, x, y);
}

/* Stock 0x08023708: inside a filled circle the colour; within 1 of the edge,
 * or inside within the edge width, its alpha less by the distance. */
static void circle_pixel(const circle *s, int32_t x, int32_t y)
{
    float dx = lumi_vfp_sub((float)(uint32_t)x, s->x), dy = lumi_vfp_sub((float)(uint32_t)y, s->y);
    float dist = lumi_vfp_sqrt(lumi_fma(dy, dy, lumi_vfp_mul(dx, dx))), d = lumi_vfp_sub(dist, s->radius), e;
    uint32_t alpha = s->colour >> 24, a;
    float af = (float)(int32_t)alpha;

    if (s->fill != 0 && s->radius >= dist) {
        blend_pixel(s->buf, s->colour, x, y);
        return;
    }
    if (!(lumi_abs(d) < 1.0f) && !(-s->edge < d && d < 0.0f))
        return;
    a = alpha - (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(af, lumi_abs(d)));
    if (s->edge > 1.0f && d < 0.0f) {
        if (s->inner != 0) {
            a = alpha - (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(lumi_vfp_div(-d, s->edge), af));
        } else {
            e = lumi_vfp_add(d, s->edge);
            a = e > 1.0f ? alpha : alpha - (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(lumi_abs(e), af));
        }
    }
    blend_pixel(s->buf, (s->colour & 0xFFFFFFu) | a << 24, x, y);
}

static void circle_rows(const circle *s, int32_t y0, int32_t y1, int32_t x0, int32_t x1)
{
    int32_t x, y;

    for (y = y0; y < y1; ++y)
        for (x = x0; x < x1; ++x)
            circle_pixel(s, x, y);
}

/* max(min(value, limit), 0) of a 32-bit sum. */
static int32_t span(uint32_t value, int32_t limit)
{
    int32_t v = as_signed(value);

    return v > limit ? limit : v < 0 ? 0 : v;
}

/* Stock 0x0802384C: from a radius of 2 the bands round the edge pixel by
 * pixel (the edge width widening them), the inside as one rectangle. */
static void draw_circle(const circle *s)
{
    float right = lumi_vfp_add(s->x, s->radius), left = lumi_vfp_sub(s->x, s->radius);
    float bottom = lumi_vfp_add(s->radius, s->y), top = lumi_vfp_sub(s->y, s->radius);
    int32_t it, ib, il, ir, x0, x1, y0, y1, f, m, g, yb, yt, xl, xr;

    if (right < 0.0f || left > 24.0f || bottom < 0.0f || top > 2.0f)
        return;
    it = lumi_vfp_i32(top);
    ib = lumi_vfp_i32(bottom);
    il = lumi_vfp_i32(left);
    ir = lumi_vfp_i32(right);
    y0 = span((uint32_t)it - 1, 2);
    y1 = span((uint32_t)ib + 2, 2);
    x0 = span((uint32_t)il - 1, KEYS);
    x1 = span((uint32_t)ir + 2, KEYS);
    if (s->radius < 2.0f) {
        circle_rows(s, y0, y1, x0, x1);
        return;
    }
    f = lumi_vfp_i32(lumi_vfp_sub(s->edge, 1.0f));
    if (f < 0)
        f = 0;
    m = lumi_vfp_i32(lumi_vfp_add(
        lumi_vfp_sub(s->radius, lumi_vfp_sqrt(lumi_vfp_mul(lumi_vfp_mul(s->radius, s->radius), 0.5f))), 0.5f));
    g = as_signed((uint32_t)m + (uint32_t)f);
    yb = span((uint32_t)ib - (uint32_t)g, 2);
    circle_rows(s, yb, y1, x0, x1);
    yt = span((uint32_t)it + (uint32_t)m + 2 + (uint32_t)f, 2);
    circle_rows(s, y0, yt, x0, x1);
    xl = span((uint32_t)il + (uint32_t)m + 2 + (uint32_t)f, KEYS);
    circle_rows(s, yt, yb, x0, xl);
    xr = span((uint32_t)ir - (uint32_t)g, KEYS);
    circle_rows(s, yt, yb, xr, x1);
    if (s->fill != 0)
        blend_rect(s->buf, s->colour, xl, yt, xr - xl, yb - yt);
}

/* Task 4's circles: the overlay dark, a ring centred on key 12, row 1. */
static void ring(lumi_lighting *l, uint32_t colour, float radius)
{
    circle s;
    uint32_t k;

    for (k = 0; k < CELLS; ++k)
        l->overlay[k] = DARK;
    s.buf = l->overlay;
    s.colour = colour;
    s.x = 12.0f;
    s.y = 1.0f;
    s.radius = radius;
    s.edge = 6.0f;
    s.fill = 0;
    s.inner = 1;
    draw_circle(&s);
}

static float phase_radius(uint8_t phase)
{
    return lumi_vfp_add(lumi_vfp_div(lumi_vfp_mul((float)phase, 12.0f), 100.0f), 0.0f);
}

/* Task 4 part E: USB mode 2 with neither state set for over a second: a
 * growing ring. */
static void usb_ring(lumi_lighting *l, const lumi_lighting_env *env, uint8_t *o, uint32_t t)
{
    if (env->usb_mode == 2 && (env->usb_state | env->usb_cluster) == 0 && t - load32(o + USB_TIME) > 1000) {
        ring(l, 0xFF1E1EFFu, phase_radius(o[USB_PHASE]));
        o[USB_PHASE] = (uint8_t)(o[USB_PHASE] + 5);
        o[USB_ON] = 1;
    } else {
        o[USB_PHASE] = 0;
        o[USB_ON] = 0;
    }
}

/* Part F: no program for over 3 seconds: a shrinking ring. */
static void link_ring(lumi_lighting *l, uint8_t *o, uint32_t t)
{
    if (l->link == 2 && t - load32(o + LINK_TIME) > 3000) {
        ring(l, 0xAAFFFFFFu, lumi_vfp_sub(12.0f, phase_radius(o[LINK_PHASE])));
        o[LINK_PHASE] = (uint8_t)(o[LINK_PHASE] + 5);
        o[LINK_ON] = 1;
    } else {
        o[LINK_PHASE] = 0;
        o[LINK_ON] = 0;
    }
}

/* Part G: for 2 seconds after USB comes up, past tick 3000, black over the
 * keys fades out. */
static void usb_fade(lumi_lighting *l, const lumi_lighting_env *env, uint8_t *o, uint32_t t)
{
    uint8_t up = connected(env);
    uint32_t st, en, g, a, k;
    float d, x;

    if (o[FADE_USB] == 0 && up) {
        o[FADE_USB] = 1;
        store32(o + FADE_START, t);
    } else {
        o[FADE_USB] = up;
    }
    st = load32(o + FADE_START);
    en = st + 2000;
    /* Stock compares with the end, which wraps with the tick: a tick below the start is then
     * inside the fade, as full black, until it passes the end. LUMI_FIX_LED_L15: the time
     * since the start, which is right across the wrap. */
    if (!((LUMI_FIX_LED_L15 ? t - st < 2000 : t < en) && t > 3000)) {
        o[FADE_ON] = 0;
        return;
    }
    d = lumi_vfp_sub((float)en, (float)st);
    if (LUMI_FIX_LED_L15) {
        x = lumi_vfp_add(lumi_vfp_div((float)(t - st), 2000.0f), 0.0f);
    } else if (d == 0.0f) {
        x = 0.0f;
    } else {
        x = lumi_vfp_add(lumi_vfp_div(lumi_vfp_sub((float)t, (float)st), d), 0.0f);
        if (x < 0.0f)
            x = 0.0f;
        else if (x > 1.0f)
            x = 1.0f;
    }
    g = (uint8_t)lumi_vcvt_u32(lumi_fma(x, 0.0f, 0.0f));
    a = lumi_vcvt_u32(lumi_fma(x, -255.0f, 255.0f));
    for (k = 0; k < KEYS; ++k)
        l->overlay[k] = a << 24 | g << 16 | g << 8 | g;
    o[FADE_ON] = 1;
}

/* Part H: after a Block Config load, the sweep across the keys. */
static void load_sweep(lumi_lighting *l, uint8_t *o, uint32_t t)
{
    uint32_t end, i, j;
    int32_t p;
    float a, d;

    if (o[LOAD_ON] == 0)
        return;
    a = (float)load32(o + LOAD_START);
    end = load32(o + LOAD_END);
    d = lumi_vfp_sub((float)end, a);
    p = d == 0.0f ? -24
                  : lumi_vfp_i32(lumi_vfp_sub(lumi_vfp_div(lumi_vfp_mul(lumi_vfp_sub((float)t, a), 144.0f), d), 24.0f));
    for (j = 0; j < KEYS; ++j) {
        i = (uint32_t)p - 1 + j;
        l->overlay[KEYS - 1 - j] = i < LUMI_LIGHTING_LOAD_SWEEP_COUNT ? lumi_lighting_load_sweep[i] : DARK;
    }
    if (t >= end)
        o[LOAD_ON] = 0;
}

/* Part I: from 0.5 to 2 seconds after the Nordic state turns 1, its sweep. */
static void state_sweep(lumi_lighting *l, const lumi_lighting_env *env, uint8_t *o, uint32_t t)
{
    uint32_t cur = env->nordic_state, prev, st, en, q, i, j;

    if (!(l->guard & 1u)) {
        l->previous = cur;
        l->guard = 1;
    }
    prev = l->previous;
    l->previous = cur;
    if (prev == 0 && cur == 1) {
        store32(o + STATE_START, t + 500);
        store32(o + STATE_END, t + 2000);
    }
    st = load32(o + STATE_START);
    en = load32(o + STATE_END);
    if (!(cur == 1 && t > st && t < en)) {
        o[STATE_ON] = 0;
        return;
    }
    q = en != st ? (t - st) * 120 / (en - st) + 24 : 24;
    o[STATE_ON] = 1;
    for (j = 0; j < KEYS; ++j) {
        i = q + 24 + j;
        l->overlay[j] = i < LUMI_LIGHTING_LINK_SWEEP_COUNT ? lumi_lighting_link_sweep[i] : DARK;
    }
}

/* Stock 0x08022658's message: the word's channels, 7 bits each. */
static void send_word(const lumi_lighting_env *env, uint8_t index, uint32_t w)
{
    uint8_t message[11] = {0xF0, 0x00, 0x21, 0x10, 0x2B, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF7};

    message[5] = index;
    message[7] = (uint8_t)(w >> 17 & 0x7Fu);
    message[8] = (uint8_t)(w >> 9 & 0x7Fu);
    message[9] = (uint8_t)(w >> 1 & 0x7Fu);
    (void)lumi_queue_push_sysex(env->nordic, message, sizeof message);
}

/* Stock 0x08022658: the frame's words 24 and 25 to the Nordic as they change. */
static void nordic_words(lumi_lighting *l, const lumi_lighting_env *env)
{
    uint32_t a = env->leds_env->frame[KEYS], b = env->leds_env->frame[KEYS + 1];

    if (a != l->sent_a) {
        send_word(env, 0, a);
        l->sent_a = a;
    }
    if (b != l->sent_b) {
        send_word(env, 1, b);
        l->sent_b = b;
    }
}

/* Stock 0x0802B844 to lumi_leds_brightness: each key's frame colour, the
 * overlay over it when there is one; then the brightness, config 36 percent
 * of lumi_consumer's (full after mode 3, and in state 5). */
static int refresh(lumi_lighting *l, const lumi_lighting_env *env, const uint32_t *overlay)
{
    const uint32_t *frame = env->leds_env->frame;
    int32_t v;
    uint8_t k, b;
    float f;
    int status;

    for (k = 0; k < KEYS; ++k)
        if ((status = lumi_leds_key(env->leds, env->leds_env, k,
                                    overlay != NULL ? lumi_argb_blend(frame[k], overlay[k]) : frame[k])) !=
            LUMI_KEYS_OK)
            return status;
    v = setting(env, 0x24);
    if (l->mode3 != 0)
        *env->brightness = 1.0f;
    f = env->state71 == 5 ? 1.0f : lumi_vfp_mul(lumi_vfp_mul((float)v, 0.01f), *env->brightness);
    b = (uint8_t)lumi_vcvt_u32(lumi_vfp_mul(f, 255.0f));
    if (env->mode == 1) {
        *env->activity = env->tick; /* 0x08024638 */
        return lumi_leds_brightness(env->leds, env->leds_env, b, 0);
    }
    return lumi_leds_brightness(env->leds, env->leds_env, b, 1);
}

void lumi_lighting_init(lumi_lighting *lighting)
{
    uint8_t *p = (uint8_t *)lighting;
    size_t i;

    if (lighting == NULL)
        return;
    for (i = 0; i < sizeof *lighting; ++i)
        p[i] = 0;
}

int lumi_lighting_task(lumi_lighting *lighting, const lumi_lighting_env *env)
{
    uint32_t t, k;
    uint8_t *o;
    int status, on;

    LUMI_REQUIRE(usable(lighting, env), LUMI_KEYS_INVALID);
    if (env->state71 == 5) {
        if (env->saving == 0 && (status = refresh(lighting, env, NULL)) != LUMI_KEYS_OK)
            return status;
        nordic_words(lighting, env);
        *env->repaint = 0;
        return LUMI_KEYS_OK;
    }
    lighting->link = env->program == 0 ? 2 : 1;
    lighting->mode3 = 0;
    if (env->scale_leds != 0)
        key_colours(lighting, env);
    nordic_words(lighting, env);
    t = env->tick;
    o = ui(lighting);
    for (k = 0; k < CELLS; ++k)
        lighting->overlay[k] = 0;
    octave_change(lighting, env, o, t);
    usb_ring(lighting, env, o, t);
    link_ring(lighting, o, t);
    usb_fade(lighting, env, o, t);
    load_sweep(lighting, o, t);
    state_sweep(lighting, env, o, t);
    on = o[USB_ON] != 0 || o[OCTAVE_ON] != 0 || o[LINK_ON] != 0 || o[FADE_ON] != 0 || o[LOAD_ON] != 0 ||
         o[STATE_ON] != 0;
    if (env->saving == 0 && (status = refresh(lighting, env, on ? lighting->overlay : NULL)) != LUMI_KEYS_OK)
        return status;
    *env->repaint = 0;
    return LUMI_KEYS_OK;
}

/* One implementation for typed task state and shared constructor state. The
 * typed view maps these addresses, while shared accesses go straight to the
 * caller's bus, including the short-circuited USB reads. */
typedef struct {
    lumi_address_bus bus;
    uint32_t (*octave)(void *context);
} ui_access;

static int refresh_ui(const ui_access *access)
{
    const lumi_address_bus *bus = &access->bus;
    const uint32_t object = 0x20011C68u, guard = 0x200110C4u;
    uint32_t t, i, link;

    t = bus->read(bus->context, 0x200102F8u, 4);
    if (!(bus->read(bus->context, guard, 4) & 1u)) {
        for (i = 0; i < LUMI_LIGHTING_UI; i += 4)
            if (i != 0x10)
                bus->write(bus->context, object + i, 4, 0);
        bus->write(bus->context, guard, 4, 1);
    }
    bus->write(bus->context, object + OCTAVE, 4, access->octave(bus->context));
    link = bus->read(bus->context, 0x2001045Cu, 4);
    bus->write(bus->context, object + USB_TIME, 4, t);
    bus->write(bus->context, object + LINK_TIME, 4, t);
    if (link != 1)
        link = bus->read(bus->context, 0x20010458u, 4);
    if (link != 1)
        link = bus->read(bus->context, 0x20010460u, 4) == 1;
    bus->write(bus->context, object + FADE_USB, 1, link);
    bus->write(bus->context, object + LOAD_START, 4, t);
    bus->write(bus->context, object + LOAD_ON, 1, 1);
    bus->write(bus->context, object + LOAD_END, 4, t + 1000);
    return LUMI_KEYS_OK;
}

typedef struct {
    lumi_lighting *lighting;
    const lumi_lighting_env *env;
} ui_typed;

static uint32_t ui_read(void *context, uint32_t at, unsigned int size)
{
    const ui_typed *state = context;
    (void)size;
    if (at == 0x200102F8u)
        return state->env->tick;
    if (at == 0x200110C4u)
        return state->lighting->ui_guard;
    if (at == 0x2001045Cu)
        return state->env->usb_mode;
    if (at == 0x20010458u)
        return state->env->usb_state;
    return state->env->usb_cluster;
}

static void ui_write(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    ui_typed *state = context;
    if (at == 0x200110C4u)
        state->lighting->ui_guard = value;
    else if (size == 1)
        state->lighting->ui[at - 0x20011C68u] = (uint8_t)value;
    else
        store32(state->lighting->ui + (at - 0x20011C68u), value);
}

static uint32_t ui_octave(void *context)
{
    const ui_typed *state = context;
    return (uint32_t)setting(state->env, 4);
}

int lumi_lighting_ui(lumi_lighting *lighting, const lumi_lighting_env *env)
{
    ui_typed state;
    ui_access access;

    if (lighting == NULL || env == NULL || env->config == NULL)
        return LUMI_KEYS_INVALID;
    state.lighting = lighting;
    state.env = env;
    access.bus.context = &state;
    access.bus.read = ui_read;
    access.bus.write = ui_write;
    access.octave = ui_octave;
    return refresh_ui(&access);
}

static uint32_t shared_read(void *context, uint32_t at, unsigned int size)
{
    const lumi_config_shared_env *env = context;
    return env->bus->read(env->bus->context, at, size);
}

static void shared_write(void *context, uint32_t at, unsigned int size, uint32_t value)
{
    const lumi_config_shared_env *env = context;
    env->bus->write(env->bus->context, at, size, value);
}

static uint32_t shared_octave(void *context)
{
    const lumi_config_shared_env *env = context;
    return lumi_config_shared_value(env->bus, lumi_config_shared_singleton(env), 4);
}

int lumi_lighting_ui_shared(const lumi_config_shared_env *env)
{
    ui_access access;

    if (env == NULL || env->bus == NULL || env->bus->read == NULL || env->bus->write == NULL)
        return LUMI_KEYS_INVALID;
    access.bus.context = (void *)env;
    access.bus.read = shared_read;
    access.bus.write = shared_write;
    access.octave = shared_octave;
    return refresh_ui(&access);
}

int lumi_lighting_overlay(lumi_lighting *lighting)
{
    if (lighting == NULL)
        return LUMI_KEYS_INVALID;
    (void)ui(lighting);
    return LUMI_KEYS_OK;
}
