#include "lumi_chord.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static lumi_chord router;
static lumi_chord_config config;

static void reset(unsigned int chord, unsigned int scale, unsigned int key, int transpose)
{
    lumi_chord_init(&router);
    lumi_chord_config_defaults(&config);
    config.chord = (int32_t)chord;
    config.scale = (int32_t)scale;
    config.key = (int32_t)key;
    config.transpose = transpose;
}

/* Sends one note; checks that every added tone follows the channel's slide CC
 * and returns the notes sent, terminated by 255.
 */
static void send(unsigned int status, unsigned int channel, unsigned int note, unsigned int velocity,
                 uint8_t notes[5])
{
    lumi_chord_output out;
    unsigned int i, n = 0;

    assert(lumi_chord_note(&router, &config, (uint8_t)status, (uint8_t)channel, (uint8_t)note,
                           (uint8_t)velocity, &out) == LUMI_KEYS_OK);
    for (i = 0; i < out.count; ++i) {
        if (i % 2) {
            assert(out.midi[i][0] == (0xB0 | channel) && out.midi[i][1] == (uint8_t)config.slide_cc);
            assert(out.midi[i][2] == router.slide[channel]);
        } else {
            assert(out.midi[i][0] == (status | channel) && out.midi[i][2] == velocity);
            notes[n++] = out.midi[i][1];
        }
    }
    assert(out.count == 0 || out.count % 2 == 1);
    notes[n] = 255;
}

static void expect(const uint8_t *notes, const char *expected)
{
    char text[32] = "";
    size_t used = 0;
    unsigned int i;

    for (i = 0; notes[i] != 255; ++i)
        used += (size_t)snprintf(text + used, sizeof text - used, i ? " %u" : "%u", notes[i]);
    if (strcmp(text, expected) != 0) {
        fprintf(stderr, "sent \"%s\", expected \"%s\"\n", text, expected);
        assert(0);
    }
}

static void test_diatonic_chords(void)
{
    uint8_t notes[5];

    reset(0, 0, 0, 0);
    send(0x90, 0, 60, 100, notes);
    expect(notes, "60");
    reset(3, 0, 0, 0); /* major triad in C major: diatonic, so D gives D minor */
    send(0x90, 0, 60, 100, notes);
    expect(notes, "60 64 67");
    send(0x90, 0, 62, 100, notes);
    expect(notes, "62 65 69");
    reset(3, 18, 0, 0); /* chromatic: parallel */
    send(0x90, 0, 62, 100, notes);
    expect(notes, "62 66 69");
    reset(7, 0, 0, 0);
    assert(lumi_chord_slide(&router, 2, 33) == LUMI_KEYS_OK);
    send(0x90, 2, 64, 90, notes);
    expect(notes, "64 67 71 74");
    reset(10, 0, 0, 0);
    send(0x90, 0, 60, 100, notes);
    expect(notes, "60 64 67 74");
    reset(1, 0, 0, 0); /* a tone above 127 is left out with its CC */
    send(0x90, 0, 120, 100, notes);
    expect(notes, "120");
    reset(8, 5, 3, 2); /* the scale applies to the untransposed note */
    send(0x90, 0, 50, 100, notes);
    expect(notes, "50 53 56 60");
}

static void test_note_off_recomputes(void)
{
    uint8_t notes[5];

    reset(3, 0, 0, 0);
    send(0x90, 0, 62, 100, notes);
    send(0x80, 0, 62, 40, notes);
    expect(notes, "62 65 69");
    /* Stock: the offsets sent, placed again, need not give the same notes. */
    reset(3, 3, 3, 0);
    send(0x90, 0, 28, 100, notes);
    expect(notes, "28 32 36");
    send(0x80, 0, 28, 0, notes);
    expect(notes, "28 32 37");
    /* A transpose change while held moves the off as well; scale changes do not. */
    reset(7, 0, 0, 0);
    send(0x90, 0, 62, 100, notes);
    expect(notes, "62 65 69 72");
    config.transpose = 1;
    config.scale = 18;
    send(0x80, 0, 62, 100, notes);
    expect(notes, "62 65 68 72");
}

static void test_slots(void)
{
    uint8_t notes[5];
    unsigned int i;

    reset(3, 0, 0, 0);
    send(0x80, 0, 60, 0, notes); /* no note-on: nothing, not even the played note */
    expect(notes, "");
    for (i = 0; i < LUMI_CHORD_SLOTS; ++i)
        send(0x90, i % 16, 40 + i, 100, notes);
    send(0x90, 0, 100, 100, notes); /* the 25th is dropped whole */
    expect(notes, "");
    send(0x80, 0, 40, 0, notes);
    expect(notes, "40 43 47");
    assert(router.slot[0].channel == 255 && router.slot[1].note == 41);
    /* A repeated note-on takes another slot; each note-off ends one. */
    reset(0, 0, 0, 0);
    send(0x90, 4, 70, 100, notes);
    send(0x90, 4, 70, 100, notes);
    assert(router.slot[1].channel == 4 && router.slot[1].note == 70);
    send(0x80, 4, 70, 0, notes);
    expect(notes, "70");
    assert(router.slot[0].channel == 255 && router.slot[1].note == 70);
    send(0x80, 4, 70, 0, notes);
    send(0x80, 4, 70, 0, notes);
    expect(notes, "");
}

static void test_domain(void)
{
    lumi_chord_output out, before;
    lumi_chord saved;
    unsigned int i;

    reset(3, 0, 0, 0);
    memset(&out, 0x5a, sizeof out);
    memcpy(&before, &out, sizeof out);
    memcpy(&saved, &router, sizeof router);
    for (i = 0; i < 6; ++i) {
        lumi_chord_config c = config;
        uint8_t status = 0x90, channel = 0, note = 60, velocity = 100;
        int expected = LUMI_KEYS_INVALID;
        switch (i) {
        case 0: c.chord = LUMI_CHORD_CHORDS; expected = LUMI_KEYS_UNSUPPORTED; break;
        case 1: c.scale = LUMI_CHORD_SCALES; expected = LUMI_KEYS_UNSUPPORTED; break;
        case 2: status = 0xA0; break;
        case 3: channel = 16; break;
        case 4: note = 128; break;
        default: velocity = 128; break;
        }
        assert(lumi_chord_note(&router, &c, status, channel, note, velocity, &out) == expected);
        assert(memcmp(&out, &before, sizeof out) == 0 && memcmp(&router, &saved, sizeof router) == 0);
    }
    assert(lumi_chord_slide(&router, 16, 0) == LUMI_KEYS_INVALID);
    assert(lumi_chord_slide(&router, 0, 128) == LUMI_KEYS_INVALID);
    assert(router.slide[0] == 64 && router.slide[1] == 0);
}

static void test_full_width_config(void)
{
    lumi_chord_output a, b;
    lumi_chord other;
    uint8_t notes[5];
    unsigned int i;

    reset(7, 0, 0, 0);
    config.key = 0x100; /* Low byte supplies shifts, not a range check. */
    config.transpose = -256; /* Position wraps after the signed comparison. */
    config.slide_cc = -1;
    send(0x90, 0, 62, 100, notes);
    expect(notes, "62 65 69 72");
    /* Note-off does not read chord/scale tables, even for unavailable ids. */
    config.chord = INT32_MAX;
    config.scale = INT32_MIN + 19;
    send(0x80, 0, 62, 0, notes);
    expect(notes, "62 65 69 72");

    reset(7, 0, 0, 0);
    config.key = 32; /* Both ARM shifts are zero, not a rotation modulo 12/32. */
    send(0x90, 0, 62, 100, notes);
    expect(notes, "62");
    config.key = INT32_MIN;
    config.transpose = INT32_MIN; /* No overflowing signed subtraction. */
    send(0x90, 0, 60, 100, notes);
    expect(notes, "60 64 67 71");

    reset(3, 18, 0, 0);
    other = router;
    assert(lumi_chord_note(&router, &config, 0x90, 2, 62, 100, &a) == LUMI_KEYS_OK);
    config.chord = INT32_MIN + 3;
    config.scale = INT32_MIN + 18;
    assert(lumi_chord_note(&other, &config, 0x90, 2, 62, 100, &b) == LUMI_KEYS_OK);
    assert(a.count == b.count && memcmp(a.midi, b.midi, 3 * a.count) == 0);
    assert(memcmp(&router, &other, sizeof router) == 0);

    /* Chord's wrapping address can name the known chromatic scale mask. */
    reset(0, 18, 0, 0);
    config.chord = -2318 + 18;
    assert(lumi_chord_note(&router, &config, 0x90, 0, 60, 100, &a) == LUMI_KEYS_OK);
    assert(a.count > 7 && a.count <= LUMI_CHORD_MAX_MESSAGES);
    /* A channel byte alone is not stock's free-slot halfword (FFFF). */
    reset(0, 0, 0, 0);
    router.slot[0].note = 0;
    for (i = 1; i < LUMI_CHORD_SLOTS; ++i)
        send(0x90, 0, 20 + i, 100, notes);
    config.chord = INT32_MAX;
    config.scale = INT32_MAX;
    send(0x90, 0, 100, 100, notes); /* Full: no table read or refusal. */
    expect(notes, "");
}

int main(void)
{
    test_diatonic_chords();
    test_note_off_recomputes();
    test_slots();
    test_domain();
    test_full_width_config();
    puts("lumi_chord: diatonic chords, recomputed note-offs, slots and argument checks passed");
    return 0;
}
