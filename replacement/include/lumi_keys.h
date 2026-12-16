/* Connected, hardware-independent stock key lifecycle / logical note engine.
 * Coverage: 24 scan pairs, attack window, stock velocity, pending release,
 * note-on/off with stock's note-channel allocation (single channel, channel
 * range, MPE zone), the held-key expression path (poly or per-channel channel
 * pressure and pitch-bend glide), the key events stock queues for LittleFoot
 * callbacks, and the frame's channel pressure. This is NOT the full stock event
 * router: note events are those stock passes to its chord router (lumi_chord.h);
 * no arpeggiator, LittleFoot VM, mode-change side effects or announcement,
 * output duplicate filter or USB. Optional host touch/pressure reports use
 * the caller's live packet/counter/flags. Saved settings are read
 * by lumi_store.h.
 */
#ifndef LUMI_KEYS_H
#define LUMI_KEYS_H

#include "lumi_sensor.h"
#include "lumi_packet.h"
#include "lumi_stock_velocity.h"
#include "lumi_velocity.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { LUMI_KEYS_IDLE, LUMI_KEYS_ATTACK, LUMI_KEYS_HELD, LUMI_KEYS_RELEASE_PENDING };
enum { LUMI_KEYS_NOTE_ON, LUMI_KEYS_NOTE_OFF, LUMI_KEYS_PITCH_BEND, LUMI_KEYS_POLY_PRESSURE,
       LUMI_KEYS_CHANNEL_PRESSURE,
       /* LittleFoot callbacks keyStrike/keyPress/keyMove/keyLift (index, value[0], value[1]) */
       LUMI_KEYS_KEY_STRIKE, LUMI_KEYS_KEY_PRESS, LUMI_KEYS_KEY_MOVE, LUMI_KEYS_KEY_LIFT };
enum { LUMI_KEYS_OK, LUMI_KEYS_INVALID, LUMI_KEYS_UNSUPPORTED, LUMI_KEYS_NUMERIC };

/* Who receives key events: stock's per-key flag (+0x00) and the global flag
 * 0x20006754, both set by the LittleFoot binding setUseDefaultKeyHandler.
 * DEFAULT: as after boot, before any program: notes and expression as MIDI.
 * LITTLEFOOT: setUseDefaultKeyHandler(false), also set whenever a program
 * initialises: key callbacks instead of notes and expression.
 * APP_DEFAULT: setUseDefaultKeyHandler(true): as DEFAULT, plus the frame's
 * channel pressure in midi_mode 2.
 */
enum { LUMI_KEYS_HANDLER_DEFAULT, LUMI_KEYS_HANDLER_LITTLEFOOT, LUMI_KEYS_HANDLER_APP_DEFAULT };

#define LUMI_KEYS_NO_KEY 255 /* event key of the frame's channel pressure */

/* Per key and frame: a note-on (preceded by a centring bend), a strike callback
 * or a note-off/lift in pass 0, then two pressure/bend messages or callbacks
 * in pass 1; plus the frame's channel pressure.
 */
#define LUMI_KEYS_MAX_EVENTS (4 * LUMI_SENSOR_KEYS + 1)

typedef struct {
    /* Stock config 2: 0 channels channel..channel_end, 1 an MPE zone of
     * mpe_members channels, 2 the single channel.
     */
    uint8_t midi_mode;
    uint8_t channel;            /* stock config 0, one-based 1..16 */
    uint8_t velocity_sensitivity;
    uint8_t fixed_velocity, fixed_velocity_value;
    uint8_t lift_sensitivity, lift_sensitivity_max;
    int8_t octave, transpose, topology_octave;
    /* Config 24, 0..14: applied to the note events by lumi_chord.h, not here.
     * arpeggiator: only 0; stock has no native arpeggiator.
     */
    uint8_t chord, arpeggiator;
    uint8_t board_variant;      /* stock strap byte 0x20000063, set at boot: 7 or 11 */
    uint8_t pressure, glide;    /* stock config 103+7m / 102+7m (m = config 20): 0 or 1 */
    uint8_t pressure_sensitivity, pressure_sensitivity_max; /* config 13 and its range max */
    /* Config 32: 0 poly pressure. 1, 2, 3, 5: channel pressure from one note per
     * channel (latest, highest key, lowest key, most pressure), held keys' in
     * modes 0 and 1, the frame's in mode 2. 4 none.
     */
    uint8_t aftertouch_mode;
    uint8_t bend_range;         /* config 3: receiver bend range 0..96, used as 1..96 */
    uint8_t glide_semitones;    /* config 41: 1..12, capped at the bend range */
    uint8_t bend_owner;         /* config 30: 1 latest, 2 highest, 3 lowest key, 4 none */
    uint8_t key_handler;        /* LUMI_KEYS_HANDLER_*; may change between frames */
    uint8_t channel_end;        /* config 1: mode 0's last channel, one-based 1..16 */
    uint8_t mpe_members;        /* config 9: mode 1's member channels, 1..15 */
    uint8_t mpe_zone;           /* config 40: mode 1, 0 lower (from channel 2), 1 upper (to 15) */
#if LUMI_FIX_V14
    /* Config 76, the program's user item 12: the velocity the curve bends to 64, 1..126; any
     * other value (0, never set) leaves the velocity as it is. */
    uint8_t velocity_mark;
#endif
} lumi_keys_config;

/* Stock's note-channel allocator: the next free channel after the last one
 * given, preferring a free channel whose last released note is this note;
 * with none free, the channel with the fewest notes, avoiding one that
 * released this note. Zero-based channels. Kept in every mode and across mode
 * changes, as stock keeps it.
 */
typedef struct {
    uint8_t mode, zone;   /* copies of configs 2 and 40: rewritten before each read */
    uint8_t lo, hi, last;
    uint8_t count[16];    /* notes sounding per channel */
    uint8_t released[16]; /* note last released per channel */
} lumi_keys_channels;

typedef struct {
    lumi_velocity_filter filter;
    lumi_stock_velocity curve;
    lumi_stock_velocity_result velocity_diagnostic;
    float first, last, filtered;
    float sensor_transform[2]; /* +0x134/+0x138: retained V4 results, not read by notes */
    float pressure_signal, release_baseline;
    float onset_pressure; /* +0x144: gates held_ticks and the pressure curve */
    uint32_t attack_count, quiet_count;
    int16_t held_ticks; /* wraps as the stock halfword */
    uint8_t state, note, channel, velocity;
    /* Held-key expression. Position is side1 - side0 across the key. */
    float side_delta, position, position_rate, pressure_rate, last_pressure;
    float glide_centre, glide_baseline, glide_window, glide_gain[2], glide;
    float recentre_pressure, range[2], extreme[2]; /* tracked, not used for output */
    float pressure_reference, peak_signal, pressure_calibration;
    int32_t glide_state; /* 0 none, 1 centred, 2 tracking */
    int16_t recentre_count;
    uint16_t output_ticks, bend_sent;
    uint8_t contact, pressure, pressure_sent, pressure_peak;
#if LUMI_FIX_V7
    float peak; /* the attack's greatest force so far, phase 0 and phase 2 */
#endif
} lumi_key_state;

typedef struct {
    lumi_keys_config config;
    float reference[3];
    uint32_t frame;
    lumi_key_state key[LUMI_SENSOR_KEYS];
    /* Sounding notes in strike order; free slots hold 255, 255, 0. */
    uint8_t sounding_key[LUMI_SENSOR_KEYS], sounding_channel[LUMI_SENSOR_KEYS];
    uint8_t sounding_pressure[LUMI_SENSOR_KEYS], sounding_count;
    /* Last pressure byte of each key, read by LittleFoot programs (stock
     * 0x2000C10A). Stock never writes key 0's (LUMI_FIX_KEY_L3).
     */
    uint8_t littlefoot_pressure[LUMI_SENSOR_KEYS];
    lumi_keys_channels channels;
    /* Not stock's (LUMI_FIX_KEY_L2): the frame's channel pressure last sent, plus one; 0 none.
     * In the structure's tail padding. */
    uint8_t frame_pressure;
} lumi_keys;

typedef struct {
    uint8_t key, kind, midi[3]; /* midi is zero for callbacks */
    /* Callback arguments after the key index, as stock queues them: strike
     * (0, velocity), press (pressure, velocity), move (bend 0..16383,
     * pressure), lift (0, lift velocity). Zero for MIDI events.
     */
    uint16_t value[2];
    float slope, mapped_velocity; /* strike diagnostics, retained on note-off/lift; 0 otherwise */
} lumi_keys_event;

typedef struct {
    uint32_t frame, timestamp_us, count; /* timestamp is a caller tag, not used as scan period */
    lumi_keys_event event[LUMI_KEYS_MAX_EVENTS];
} lumi_keys_result;

/* Defaults observed in the compiled config table (single channel 1). Not loaded
 * device settings; see lumi_store.h for those. Features outside the coverage
 * above are absent, not implicitly reproduced by these defaults. The board
 * variant default 7 is the .data value; stock main replaces it from GPIO straps.
 */
void lumi_keys_config_defaults(lumi_keys_config *config);

#if LUMI_FIX_V14
/* LUMI_FIX_V14: a struck velocity 1..127 bent through 0 -> 0, mark -> 64, 127 -> 127, by two
 * quadratics that meet at the mark with slope 1, rounded to the nearest and kept at 1 or more:
 * rising, and the velocity itself at mark 64. A mark outside 1..126 leaves the velocity as it
 * is. The owner's program draws the same integers on its velocity curve page. */
uint8_t lumi_keys_velocity_curve(uint8_t velocity, uint8_t mark);
#endif

/* Returns a LUMI_KEYS_* status. Output is unchanged on failure. References are
 * volatile startup values, not the device's saved calibration. Per-key initial
 * curve history and pressure calibration come from constructor defaults, not a
 * device dump.
 */
int lumi_keys_init(lumi_keys *engine, const lumi_keys_config *config, const float reference[3]);

/* Feed one complete acquisition frame; processes pass 0 for all keys then pass
 * 1 for all keys, as observed in stock. Direct-pair entry supports isolation
 * tests or a caller that already decoded the frame. Events are logical messages
 * before stock chord/arp/topology/router/transport processing; they are not sent.
 * Invalid/unsupported/numeric failures leave engine and result unchanged.
 * Objects must not overlap. Config may be changed between calls within the
 * supported domain; note-off and expression retain the note and channel
 * selected on strike. No heap or device I/O.
 */
int lumi_keys_step(lumi_keys *engine, const lumi_sensor_frame *frame,
                   uint32_t timestamp_us, lumi_keys_result *result);
int lumi_keys_step_pairs(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                          uint32_t timestamp_us, lumi_keys_result *result);

/* Host report state owned by lumi_consumer and the VM/topology. Optional in
 * the entry below (NULL disables reporting). All members are required when
 * non-NULL. frames is read as a signed halfword, as stock reads 0x2000126C;
 * suppress is topology byte +0xE62 (record 0 +0x1A). api is 0x2000443C.
 * The packet, send and frames are modified at the actual key call sites,
 * even when no room remains. They must not overlap the engine/result/pairs.
 * Engine/result keep the old transactional API; report effects already made
 * remain on a subsequent numeric failure. No counter increment/reset at the
 * end of a consumer iteration is performed here: that belongs to its caller.
 */
typedef struct {
    lumi_packet_large *packet;
    uint16_t *frames;
    uint8_t *send;
    const uint8_t *api, *suppress;
} lumi_keys_report;

int lumi_keys_step_pairs_report(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                                  uint32_t timestamp_us, lumi_keys_result *result,
                                  const lumi_keys_report *report);

/* In-place application entry: each event is delivered synchronously at its
 * original emission site, before later key state/report effects. The sink may
 * observe the same live engine; it must not reenter or mutate that engine,
 * pairs or config. A native numeric failure keeps the processed prefix, not
 * the transactional semantics of step_pairs. A sink that cannot represent an
 * output must stop its application, rather than silently return. No result
 * accumulation, frame-counter tail or transport policy is invented here. */
typedef struct {
    void *context;
    void (*emit)(void *context, const lumi_keys_event *event);
} lumi_keys_sink;

int lumi_keys_run_pairs(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                         const lumi_keys_report *report, const lumi_keys_sink *sink);

#ifdef __cplusplus
}
#endif
#endif
