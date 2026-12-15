/* Stock's chord and scale expansion of sent notes: the router stock passes
 * every note-on and note-off it sends through, from the key engine and from
 * LittleFoot sendNoteOn/sendNoteOff alike (lumi_keys.h note events are its
 * input). The played note is sent first. Each added chord tone follows a
 * control change re-sending the channel's last slide value, sounds on the
 * played note's channel with its velocity, and is moved onto the scale as stock
 * moves it, so chords are diatonic.
 *
 * Stock baseline, defects included: a note-off recomputes the tones from the
 * offsets its note-on sent instead of replaying them, so it can end a
 * different note than the one sounding; a transpose change between note-on and
 * note-off does the same. 24 notes can sound; a further note-on is dropped
 * whole, and a note-off without a sounding note-on sends nothing. Chord and
 * scale lookups outside the two known tables are unsupported, only when stock
 * actually reads them. Nothing arpeggiates: stock has no native arpeggiator.
 */
#ifndef LUMI_CHORD_H
#define LUMI_CHORD_H

#include "lumi_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CHORD_CHORDS 15
#define LUMI_CHORD_SCALES 19
#define LUMI_CHORD_SLOTS 24
/* A 16-bit tone mask: the root, then up to 15 tones after control changes.
 * Cross-table address aliases can have more tones than the named chords. */
#define LUMI_CHORD_MAX_MESSAGES 31

typedef struct {
    int32_t chord;      /* config 24: full-width table index, normally 0..14 */
    int32_t scale;      /* config 22: full-width table index, normally 0..18 */
    int32_t key;        /* config 27: low byte supplies ARM register-shift counts */
    int32_t transpose;  /* config 5: signed comparison, then byte-wrapped position */
    int32_t slide_cc;   /* config 6: low byte re-sent before added tones, not 7-bit masked */
} lumi_chord_config;

typedef struct {
    uint8_t channel, note;  /* 255, 255 when free */
    uint16_t offsets;       /* bit n: a tone n semitones above the note was sent, n < 16 */
    uint16_t scale;         /* the pitch classes the note-on used, rotated to its key */
} lumi_chord_slot;

typedef struct {
    lumi_chord_slot slot[LUMI_CHORD_SLOTS];
    uint8_t slide[16];  /* last slide value per zero-based channel */
} lumi_chord;

typedef struct {
    unsigned int count;
    uint8_t midi[LUMI_CHORD_MAX_MESSAGES][3];
} lumi_chord_output;

/* The stock defaults: no chord, C major, no transpose, slide CC 74. */
void lumi_chord_config_defaults(lumi_chord_config *config);

/* Stock's boot state: no note sounding, slide value 64 on channel 0, 0 elsewhere. */
void lumi_chord_init(lumi_chord *chord);

/* One note through the router: status 0x90 (note-on) or 0x80 (note-off),
 * zero-based channel, note and velocity 0..127. LUMI_KEYS_OK, also when stock
 * sends nothing (no free slot, or no sounding note-on to end);
 * Config values are not range-checked or narrowed at this boundary. On note-on
 * with room, indices form wrapping 32-bit halfword addresses as in stock; only
 * the known chord/scale tables can be read. Other table reads return
 * LUMI_KEYS_UNSUPPORTED. Note-off uses its slot, and a full router reads neither
 * table. LUMI_KEYS_INVALID for invalid pointers or note arguments. Nothing
 * changes on failure.
 */
int lumi_chord_note(lumi_chord *chord, const lumi_chord_config *config, uint8_t status, uint8_t channel,
                    uint8_t note, uint8_t velocity, lumi_chord_output *out);

/* Records a slide value sent on a channel, for chords to re-send. Stock's raw
 * sender records data2 & 0x7F of every control change on controller config 6
 * that reaches it outside a SysEx, before its duplicate filter; lumi_midi_out
 * calls this there.
 * LUMI_KEYS_INVALID for a channel above 15 or a value above 127.
 */
int lumi_chord_slide(lumi_chord *chord, uint8_t channel, uint8_t value);

#ifdef __cplusplus
}
#endif

#endif
