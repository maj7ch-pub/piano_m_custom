#include "lumi_chord.h"
#include "lumi_fix.h"

#include <stddef.h>

#define T(n) (1u << (n))

/* Chord tones as semitones above the played note, by config 24. */
static const uint16_t chords[LUMI_CHORD_CHORDS] = {
    T(0),                           /* the note alone */
    T(0) | T(12),                   /* octave */
    T(0) | T(7),                    /* fifth */
    T(0) | T(4) | T(7),             /* major */
    T(0) | T(3) | T(7),             /* minor */
    T(0) | T(5) | T(7),             /* sus4 */
    T(0) | T(2) | T(7),             /* sus2 */
    T(0) | T(4) | T(7) | T(10),     /* dominant seventh */
    T(0) | T(4) | T(7) | T(11),     /* major seventh */
    T(0) | T(3) | T(7) | T(10),     /* minor seventh */
    T(0) | T(4) | T(7) | T(14),     /* add 9 */
    T(0) | T(3) | T(7) | T(14),     /* minor add 9 */
    T(0) | T(3) | T(6),             /* diminished */
    T(0) | T(4) | T(8),             /* augmented */
    T(0) | T(3) | T(6) | T(10)      /* half-diminished seventh */
};

/* Scales as pitch classes above their root, by config 22. */
static const uint16_t scales[LUMI_CHORD_SCALES] = {
    T(0) | T(2) | T(4) | T(5) | T(7) | T(9) | T(11),            /* major */
    T(0) | T(2) | T(3) | T(5) | T(7) | T(8) | T(10),            /* natural minor */
    T(0) | T(2) | T(3) | T(5) | T(7) | T(8) | T(11),            /* harmonic minor */
    T(0) | T(2) | T(5) | T(7) | T(10),                          /* suspended pentatonic */
    T(0) | T(2) | T(4) | T(7) | T(9),                           /* major pentatonic */
    T(0) | T(3) | T(5) | T(7) | T(10),                          /* minor pentatonic */
    T(0) | T(3) | T(5) | T(6) | T(7) | T(10),                   /* blues */
    T(0) | T(2) | T(3) | T(5) | T(7) | T(9) | T(10),            /* dorian */
    T(0) | T(1) | T(3) | T(5) | T(7) | T(8) | T(10),            /* phrygian */
    T(0) | T(2) | T(4) | T(6) | T(7) | T(9) | T(11),            /* lydian */
    T(0) | T(2) | T(4) | T(5) | T(7) | T(9) | T(10),            /* mixolydian */
    T(0) | T(1) | T(3) | T(5) | T(6) | T(8) | T(10),            /* locrian */
    T(0) | T(2) | T(4) | T(6) | T(8) | T(10),                   /* whole tone */
    T(0) | T(2) | T(3) | T(5) | T(6) | T(8) | T(9) | T(11),     /* whole-half diminished */
    T(0) | T(2) | T(4) | T(5) | T(6) | T(8) | T(10),            /* major locrian */
    T(0) | T(4) | T(6) | T(7) | T(11),                          /* pentatonic with raised fourth */
    T(0) | T(4) | T(5) | T(7) | T(11),                          /* Ryukyu */
    T(0) | T(1) | T(3) | T(4) | T(5) | T(6) | T(8) | T(10),     /* eight-tone Spanish */
    0x0FFFu                                                     /* chromatic */
};

/* Stock's LDRH [base, index, LSL #1] uses all index bits and wraps its address.
 * Resolve only addresses whose musical tables are independently represented
 * above. Unrelated flash/RAM is not a substitute table or an embedded image. */
static int table_word(uint32_t base, int32_t index, unsigned int *word)
{
    uint32_t address = base + ((uint32_t)index << 1);

    if (address >= 0x08031B50u && address - 0x08031B50u < 2u * LUMI_CHORD_CHORDS) {
        *word = chords[(address - 0x08031B50u) / 2];
        return 1;
    }
    if (address >= 0x08030934u && address - 0x08030934u < 2u * LUMI_CHORD_SCALES) {
        *word = scales[(address - 0x08030934u) / 2];
        return 1;
    }
    return 0;
}

/* The loaded halfword is nonnegative even for ASR. ARM register shifts use
 * the low byte of the count and give zero at counts >= 32, not count % 32. */
static unsigned int rotate_scale(unsigned int scale, int32_t key)
{
    unsigned int left = (uint8_t)key, right = (12u - left) & 255u;

    return ((left < 32 ? (scale << left) & 0xFFFu : 0) |
            (right < 32 ? scale >> right : 0)) & 0xFFFFu;
}

void lumi_chord_config_defaults(lumi_chord_config *config)
{
    config->chord = 0;
    config->scale = 0;
    config->key = 0;
    config->transpose = 0;
    config->slide_cc = 74;
}

void lumi_chord_init(lumi_chord *chord)
{
    unsigned int i;

    for (i = 0; i < LUMI_CHORD_SLOTS; ++i) {
        chord->slot[i].channel = chord->slot[i].note = 255;
        chord->slot[i].offsets = chord->slot[i].scale = 0;
    }
    for (i = 0; i < 16; ++i)
        chord->slide[i] = 0;
    chord->slide[0] = 64;
}

int lumi_chord_slide(lumi_chord *chord, uint8_t channel, uint8_t value)
{
    if (chord == NULL || channel > 15 || value > 127)
        return LUMI_KEYS_INVALID;
    chord->slide[channel] = value;
    return LUMI_KEYS_OK;
}

/* Where the chord tone `tone` semitones above the note sounds, or -1 to leave
 * it out. position: the untransposed note; sent: the offsets sent so far. A tone
 * on the scale and clear of the tone below stays; otherwise it moves down to
 * the scale (up to 3 semitones, staying clear of the tone below) or else up
 * (up to 3, below the next chord tone). The upward search checks bits through
 * 15, then takes pitch class 0 as on the scale without testing it. With no
 * next chord tone the distance is 12 - tone, as stock.
 */
static int place(unsigned int tones, unsigned int scale, unsigned int sent, int position, int tone)
{
    int pitch = (position + tone) % 12, below = tone - 1, down = 0, up = 12 - pitch, next = 12 - tone, j;

    while (!(sent >> below & 1u))
        --below;
    if (scale >> pitch & 1u && below + 1 < tone)
        return tone;
    for (j = pitch - 1; j >= 0; --j)
        if (scale >> j & 1u) {
            down = pitch - j;
            break;
        }
    for (j = pitch + 1; j < 16; ++j)
        if (scale >> j & 1u) {
            up = j - pitch;
            break;
        }
    for (j = tone + 1; j < 16; ++j)
        if (tones >> j & 1u) {
            next = j - tone;
            break;
        }
    if (down > 0 && down < 4 && below + 2 < tone - down)
        return tone - down;
    if (up > 3 || next <= up)
        return -1;
    return tone + up;
}

static void put(lumi_chord_output *out, unsigned int status, unsigned int data1, unsigned int data2)
{
    if (out->count < LUMI_CHORD_MAX_MESSAGES) {
        out->midi[out->count][0] = (uint8_t)status;
        out->midi[out->count][1] = (uint8_t)data1;
        out->midi[out->count][2] = (uint8_t)data2;
        ++out->count;
    }
}

int lumi_chord_note(lumi_chord *chord, const lumi_chord_config *config, uint8_t status, uint8_t channel,
                    uint8_t note, uint8_t velocity, lumi_chord_output *out)
{
    unsigned int tones = 0, scale = 0, sent = 1, i, empty = LUMI_CHORD_SLOTS, found = LUMI_CHORD_SLOTS;
    int position, tone;

    if (chord == NULL || config == NULL || out == NULL || (status != 0x90 && status != 0x80) ||
        channel > 15 || note > 127 || velocity > 127)
        return LUMI_KEYS_INVALID;
    for (i = 0; i < LUMI_CHORD_SLOTS; ++i) {
        const lumi_chord_slot *slot = &chord->slot[i];
        if (empty == LUMI_CHORD_SLOTS && slot->channel == 255 && slot->note == 255)
            empty = i;
        if (found == LUMI_CHORD_SLOTS && slot->channel == channel && slot->note == note)
            found = i;
    }
    if (status == 0x90) {
        /* A repeated note-on takes a second slot in stock; fixed, it keeps its own. */
        if (LUMI_FIX_C3 && found < LUMI_CHORD_SLOTS)
            empty = found;
        if (empty == LUMI_CHORD_SLOTS) {
            out->count = 0;
            return LUMI_KEYS_OK;
        }
        if (LUMI_FIX_C5) {
            /* An id past its table: no chord, the chromatic scale. */
            tones = chords[(uint32_t)config->chord < LUMI_CHORD_CHORDS ? config->chord : 0];
            scale = scales[(uint32_t)config->scale < LUMI_CHORD_SCALES ? config->scale : LUMI_CHORD_SCALES - 1];
        } else if (!table_word(0x08031B50u, config->chord, &tones) ||
                   !table_word(0x08030934u, config->scale, &scale)) {
            return LUMI_KEYS_UNSUPPORTED;
        }
        scale = rotate_scale(scale, config->key);
    } else if (found < LUMI_CHORD_SLOTS) {
        tones = chord->slot[found].offsets;
        scale = chord->slot[found].scale;
    } else if (LUMI_FIX_C4) {
        tones = T(0); /* no slot: the played note's note-off alone */
    }
    out->count = 0;
    position = (int32_t)note >= config->transpose ?
               (uint8_t)((uint32_t)note - (uint32_t)config->transpose) : 0;
    for (i = 0; i < 16; ++i) {
        if (!(tones >> i & 1u))
            continue;
        /* Stock places a note-off's tones again, from the offsets its note-on sent, which
         * can give other notes (C1) and does after a transpose change (C2). Fixed: the
         * offsets are the notes that sound, and the note-off ends exactly those. */
        if ((LUMI_FIX_C1 || LUMI_FIX_C2) && status == 0x80)
            tone = (int)i;
        else
            tone = i == 0 ? 0 : place(tones, scale, sent, position, (int)i);
        if (tone < 0 || note + tone > 127)
            continue;
        if (i != 0)
            put(out, 0xB0u | channel, (uint8_t)config->slide_cc, chord->slide[channel]);
        sent = (sent | T(tone)) & 0xFFFFu;
        put(out, status | channel, (unsigned int)(note + tone), velocity);
    }
    if (status == 0x90) {
        /* The tones a repeated note-on's first one sounded are still to be ended. */
        if (LUMI_FIX_C3 && found < LUMI_CHORD_SLOTS)
            sent |= chord->slot[found].offsets;
        chord->slot[empty].channel = channel;
        chord->slot[empty].note = note;
        chord->slot[empty].offsets = (uint16_t)sent;
        chord->slot[empty].scale = (uint16_t)scale;
    } else if (found < LUMI_CHORD_SLOTS) {
        chord->slot[found].channel = chord->slot[found].note = 255;
        chord->slot[found].offsets = chord->slot[found].scale = 0;
    }
    return LUMI_KEYS_OK;
}
