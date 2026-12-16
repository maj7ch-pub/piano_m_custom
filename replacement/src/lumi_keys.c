#include "lumi_keys.h"
#include "lumi_f32.h"
#include "lumi_fix.h"
#include "lumi_stock_transform.h"

#include <stddef.h>

/* No entry in docs/STOCK_QUIRKS.md: a setting outside its range is clamped (clamp_config)
 * where the replica refuses it with LUMI_KEYS_INVALID, which stops the application. */
#ifndef LUMI_FIX_KEYS_CONFIG
#define LUMI_FIX_KEYS_CONFIG LUMI_FIX
#endif

static int check_config(const lumi_keys_config *config)
{
    if (config == NULL || config->channel < 1 || config->channel > 16 ||
        config->velocity_sensitivity > 127 || config->fixed_velocity > 1 ||
        config->fixed_velocity_value < 1 || config->fixed_velocity_value > 127 ||
        config->lift_sensitivity > 127 ||
        config->lift_sensitivity_max > 127 || config->octave < -10 || config->octave > 10 ||
        config->transpose < -11 || config->transpose > 11 ||
        config->topology_octave < -12 || config->topology_octave > 12 ||
        (!LUMI_FIX_KEYS_CONFIG && config->board_variant != 7 && config->board_variant != 11) ||
        config->pressure > 1 || config->glide > 1 || config->pressure_sensitivity > 127 ||
        config->pressure_sensitivity_max > 127 || config->aftertouch_mode > 5 ||
        config->bend_range > 96 || config->glide_semitones < 1 || config->glide_semitones > 12 ||
        config->bend_owner < 1 || config->bend_owner > 4 ||
        config->key_handler > LUMI_KEYS_HANDLER_APP_DEFAULT || config->midi_mode > 2 ||
        config->channel_end < 1 || config->channel_end > 16 ||
        config->mpe_members < 1 || config->mpe_members > 15 || config->mpe_zone > 1)
        return LUMI_KEYS_INVALID;
    /* Chords are lumi_chord.h's, past stock's 15 chords unsupported; no arpeggiator. Neither
     * is read here: with the fix they pass, and lumi_chord.c gives such a chord a meaning. */
    return !LUMI_FIX_C5 && (config->chord > 14 || config->arpeggiator != 0) ? LUMI_KEYS_UNSUPPORTED :
                                                                               LUMI_KEYS_OK;
}

/* Each setting a stored record, a host or a program can put outside its range, to the
 * nearest value inside it. The board variant is only ever compared with 7. */
static void clamp_config(lumi_keys_config *config)
{
    static const struct {
        uint8_t offset, low, high;
    } limits[] = {
        {offsetof(lumi_keys_config, midi_mode), 0, 2},
        {offsetof(lumi_keys_config, channel), 1, 16},
        {offsetof(lumi_keys_config, velocity_sensitivity), 0, 127},
        {offsetof(lumi_keys_config, fixed_velocity), 0, 1},
        {offsetof(lumi_keys_config, fixed_velocity_value), 1, 127},
        {offsetof(lumi_keys_config, lift_sensitivity), 0, 127},
        {offsetof(lumi_keys_config, lift_sensitivity_max), 0, 127},
        {offsetof(lumi_keys_config, pressure), 0, 1},
        {offsetof(lumi_keys_config, glide), 0, 1},
        {offsetof(lumi_keys_config, pressure_sensitivity), 0, 127},
        {offsetof(lumi_keys_config, pressure_sensitivity_max), 0, 127},
        {offsetof(lumi_keys_config, aftertouch_mode), 0, 5},
        {offsetof(lumi_keys_config, bend_range), 0, 96},
        {offsetof(lumi_keys_config, glide_semitones), 1, 12},
        {offsetof(lumi_keys_config, bend_owner), 1, 4},
        {offsetof(lumi_keys_config, key_handler), 0, LUMI_KEYS_HANDLER_APP_DEFAULT},
        {offsetof(lumi_keys_config, channel_end), 1, 16},
        {offsetof(lumi_keys_config, mpe_members), 1, 15},
        {offsetof(lumi_keys_config, mpe_zone), 0, 1},
    };
    int8_t *shift[] = {&config->octave, &config->transpose, &config->topology_octave};
    unsigned int i;

    for (i = 0; i < sizeof limits / sizeof limits[0]; ++i) {
        uint8_t *value = (uint8_t *)config + limits[i].offset;

        *value = *value < limits[i].low ? limits[i].low : *value > limits[i].high ? limits[i].high : *value;
    }
    /* The octave within 10, the transpose within 11, the topology octave within 12. */
    for (i = 0; i < 3; ++i) {
        int limit = 10 + (int)i, value = *shift[i];

        *shift[i] = (int8_t)(value < -limit ? -limit : value > limit ? limit : value);
    }
}

/* Byte-wise: the config has byte alignment, and the freestanding M4F link
 * provides no unaligned memcpy helper.
 */
static void copy_config(lumi_keys_config *to, const lumi_keys_config *from)
{
    const uint8_t *source = (const uint8_t *)from;
    uint8_t *destination = (uint8_t *)to;
    size_t i;

    for (i = 0; i < sizeof *from; ++i)
        destination[i] = source[i];
}

void lumi_keys_config_defaults(lumi_keys_config *config)
{
    const lumi_keys_config defaults = {2, 1, 64, 0, 127, 127, 127, 0, 0, 0, 0, 0, 7,
                                       1, 1, 127, 127, 0, 48, 1, 1, LUMI_KEYS_HANDLER_DEFAULT,
                                       16, 15, 0
#if LUMI_FIX_V14
                                       , 0 /* no curve */
#endif
                                       };
    copy_config(config, &defaults);
}

#if LUMI_FIX_V14
uint8_t lumi_keys_velocity_curve(uint8_t velocity, uint8_t mark)
{
    int32_t v = velocity > 127 ? 127 : velocity, m = mark, n, u, out;

    if (m < 1 || m > 126)
        return velocity;
    if (v < m) {
        /* v (128 - m) / m + v^2 (m - 64) / m^2: 0 at 0, 64 at m, slope 1 at m. */
        out = (v * ((128 - m) * m + (m - 64) * v) + m * m / 2) / (m * m);
    } else {
        /* The same from 127 down, in u = 127 - v and n = 127 - m: 127 at 127, 64 at m. */
        u = 127 - v;
        n = 127 - m;
        out = 127 - (u * ((126 - n) * n + (n - 63) * u) + n * n / 2) / (n * n);
    }
    return (uint8_t)(out < 1 ? 1 : out);
}
#endif

/* Stock 0x0802A026: lo..hi are set by the mode at each allocation. */
static uint8_t allocate_channel(lumi_keys_channels *s, const lumi_keys_config *config, uint8_t note)
{
    unsigned int c, ch, vacant = 0, same = 16, after = 16, first = 16;

    s->mode = config->midi_mode;
    s->zone = config->mpe_zone;
    if (config->midi_mode == 1 && config->mpe_zone == 0) {
        s->lo = 1;
        s->hi = config->mpe_members;
    } else if (config->midi_mode == 1) {
        s->lo = (uint8_t)(15 - config->mpe_members);
        s->hi = 14;
    } else if (config->midi_mode == 0) {
        s->lo = (uint8_t)(config->channel - 1);
        s->hi = (uint8_t)(config->channel_end - 1);
    } else {
        s->lo = s->hi = (uint8_t)(config->channel - 1);
    }
    if (config->midi_mode == 2) {
        ch = s->lo;
    } else {
        for (c = s->lo; c <= s->hi; ++c)
            if (s->count[c] == 0) {
                if (s->released[c] == note)
                    same = c; /* the highest such */
                ++vacant;
                if (first == 16)
                    first = c;
                if (s->last < c && after == 16)
                    after = c;
            }
        if (vacant) {
            ch = same < 16 ? same : after < 16 ? after : first;
        } else {
            /* Steal: fewest notes, +5 for having released this note, -1 for a busy
             * channel that released a note within 4 semitones (8-bit wrapping
             * distance, as stock). lo > hi (a range end below its start) gives lo.
             */
            unsigned int best = 255;

            ch = s->lo;
            for (c = s->lo; c <= s->hi; ++c) {
                unsigned int score = s->count[c], up = (uint8_t)(note - s->released[c]);
                int distance = up < 128 ? (int)up : (int)up - 256;

                if (distance < 0) {
                    unsigned int down = (uint8_t)(s->released[c] - note);
                    distance = down < 128 ? (int)down : (int)down - 256;
                }
                if (distance == 0)
                    score = (uint8_t)(score + 5);
                else if (distance < 5 && score != 0)
                    --score;
                if (score < best) {
                    best = score;
                    ch = c;
                }
            }
        }
    }
    s->last = (uint8_t)ch;
    ++s->count[ch];
    return (uint8_t)ch;
}

/* Stock 0x0802A198. */
static void release_channel(lumi_keys_channels *s, uint8_t note, uint8_t ch)
{
    if (ch > 15)
        return;
    s->released[ch] = note;
    if (s->count[ch])
        --s->count[ch];
}

static int black_key(unsigned int index)
{
    /* key 0 is a C; the black pitches 1, 3, 6, 8 and 10 as a mask */
    return (int)((0x54Au >> (index % 12)) & 1u);
}

static int edge_key(unsigned int index)
{
    return index == 0 || index == LUMI_SENSOR_KEYS - 1;
}

/* A zeroed key's values that are not 0. */
static inline __attribute__((always_inline)) void init_key(lumi_key_state *key, unsigned int index)
{
    lumi_velocity_filter_reset(&key->filter);
    (void)lumi_stock_velocity_init(&key->curve, index);
#if LUMI_FIX_V6
    /* V6: one range for every key, with stock's per-key shapes. Trimmed as stock trims (1 %
     * above the least, 20 % below the greatest) it is 10.0625 to 353.21875: under V7, velocity
     * 1 up to 59.9 counts and 127 from 2,102.5 (docs/fixes/v2-1.md). Every step of the trim is
     * exact in float, so the top of the range maps to 127.0, not 126.99. strike() keeps the
     * measure inside it, so the map never moves it. */
    key->curve.minimum = 5.71875f;
    key->curve.maximum = 440.09375f;
#endif
    key->note = 255;
    key->glide_gain[0] = key->glide_gain[1] = 1.0f;
    key->recentre_count = 100;
    key->bend_sent = 0xFFFF;
    key->peak_signal = 2100.0f;
    key->pressure_calibration = black_key(index) ? 3500.0f : 2400.0f;
}

int lumi_keys_init(lumi_keys *engine, const lumi_keys_config *config, const float reference[3])
{
    lumi_keys next = {0};
    unsigned int i;
    int status = check_config(config);

    if (engine == NULL || reference == NULL)
        return LUMI_KEYS_INVALID;
    if (status != LUMI_KEYS_OK)
        return status;
    for (i = 0; i < 3; ++i) {
        if (!(reference[i] >= 0.0f) || !lumi_finite(reference[i]))
            return LUMI_KEYS_INVALID;
        next.reference[i] = reference[i];
    }
    copy_config(&next.config, config);
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i) {
        init_key(&next.key[i], i);
        next.sounding_key[i] = next.sounding_channel[i] = 255;
    }
    /* Stock's boot state: lower zone of 15, and channel 0 "released" no note. */
    next.channels.mode = 1;
    next.channels.lo = 1;
    next.channels.hi = next.channels.last = 15;
    next.channels.released[0] = 255;
    *engine = next;
    return LUMI_KEYS_OK;
}

#ifndef LUMI_DEVICE
static int valid_pair(const lumi_sensor_pair *pair)
{
    return pair->side[0] >= 0.0f && pair->side[0] <= 4095.0f &&
           pair->side[1] >= 0.0f && pair->side[1] <= 4095.0f;
}
#endif

static inline __attribute__((always_inline)) int empty(const lumi_sensor_pair *pair, const lumi_key_state *key)
{
    return (pair->side[0] < 0.01f && pair->side[1] < 0.01f) || key->filtered <= 0.0f;
}

#if LUMI_FIX_V7
/* V7: the frame's greatest force, phase 0's two sides and phase 2's larger one. */
static inline __attribute__((always_inline)) float frame_force(const lumi_sensor_pair *pair)
{
    float force = pair->side[0] > pair->side[1] ? pair->side[0] : pair->side[1];

    return pair->later > force ? pair->later : force;
}
#endif

static int update_signals(lumi_key_state *key, const lumi_sensor_pair *pair)
{
    float a = pair->side[0], b = pair->side[1], combined;

    if (a == 0.0f) {
        combined = b;
    } else if (b == 0.0f) {
        combined = a;
    } else {
        a = 22937.6f / a - 5.6f;
        b = 22937.6f / b - 5.6f;
        combined = 22937.6f / ((a * b) / (a + b) + 5.6f);
    }
    if (!lumi_finite(combined))
        return 0;
    key->pressure_signal = lumi_fma(combined, 0.25f, key->pressure_signal * 0.75f);
    if (!lumi_velocity_filter_step(&key->filter, pair, &key->filtered))
        return 0;
    if (key->pressure_signal < 512.0f)
        key->release_baseline = lumi_fma(key->pressure_signal, 0.2f,
                                        key->release_baseline * 0.8f);
    return lumi_finite(key->pressure_signal) && lumi_finite(key->release_baseline);
}

static void reset_attack(lumi_key_state *key)
{
    lumi_velocity_filter_reset(&key->filter);
    key->attack_count = key->quiet_count = 0;
    key->first = key->last = 0.0f;
    /* Stock clears +0xB8 (not modelled), not the +0xBC release LPF, this frame's
     * +0x140 signal or the pressure LPF here.
     */
}

static uint8_t note_number(const lumi_keys_config *config, unsigned int index)
{
    int base = 48 + config->transpose + 12 * (config->octave + config->topology_octave);
    int note;

    /* The base is saturated BEFORE adding the physical key index. */
    base = base < 0 ? 0 : base > 127 ? 127 : base;
    note = base + (int)index;
    return (uint8_t)(note > 127 ? 127 : note);
}

typedef struct {
    lumi_keys_result *result;
    const lumi_keys_sink *sink;
    lumi_keys_event current;
} key_output;

static lumi_keys_event *event_begin(key_output *output, unsigned int index, int kind,
                                    unsigned int status, unsigned int data1, unsigned int data2)
{
    lumi_keys_event *event = &output->current;
    event->key = (uint8_t)index;
    event->kind = (uint8_t)kind;
    event->midi[0] = (uint8_t)status;
    event->midi[1] = (uint8_t)(data1 & 127);
    event->midi[2] = (uint8_t)(data2 & 127);
    event->value[0] = event->value[1] = 0;
    event->slope = event->mapped_velocity = 0.0f;
    return event;
}

static void publish(key_output *output)
{
    if (output->result != NULL)
        output->result->event[output->result->count++] = output->current;
    if (output->sink != NULL)
        output->sink->emit(output->sink->context, &output->current);
}

static void emit(key_output *output, unsigned int index, int kind,
                 unsigned int status, unsigned int data1, unsigned int data2)
{
    (void)event_begin(output, index, kind, status, data1, data2);
    publish(output);
}

static void emit_callback(key_output *output, unsigned int index, int kind,
                           uint16_t value0, uint16_t value1)
{
    lumi_keys_event *event = event_begin(output, index, kind, 0, 0, 0);
    event->value[0] = value0;
    event->value[1] = value1;
    publish(output);
}

static void emit_key_edge(key_output *output, const lumi_key_state *key, unsigned int index,
                           int kind, uint16_t value1)
{
    lumi_keys_event *event = event_begin(output, index, kind, 0, 0, 0);
    event->value[1] = value1;
    event->slope = key->velocity_diagnostic.slope;
    event->mapped_velocity = key->velocity_diagnostic.mapped;
    publish(output);
}

static void emit_note(key_output *output, const lumi_key_state *key,
                       unsigned int index, int kind, uint8_t velocity)
{
    lumi_keys_event *event = event_begin(output, index, kind,
        (kind == LUMI_KEYS_NOTE_ON ? 0x90u : 0x80u) | key->channel, key->note, velocity);
    event->slope = key->velocity_diagnostic.slope;
    event->mapped_velocity = key->velocity_diagnostic.mapped;
    publish(output);
}

static void emit_bend(key_output *result, const lumi_key_state *key,
                      unsigned int index, uint16_t bend)
{
    emit(result, index, LUMI_KEYS_PITCH_BEND, 0xE0u | key->channel, bend, bend >> 7);
}

static void sound(lumi_keys *engine, unsigned int index, uint8_t channel)
{
    unsigned int slot = engine->sounding_count;

    if (slot >= LUMI_SENSOR_KEYS) /* unreachable: one entry per sounding key */
        return;
    engine->sounding_key[slot] = (uint8_t)index;
    engine->sounding_channel[slot] = channel;
    engine->sounding_pressure[slot] = 0;
    engine->sounding_count = (uint8_t)(slot + 1);
}

static void silence(lumi_keys *engine, unsigned int index)
{
    unsigned int i;

    for (i = 0; i < LUMI_SENSOR_KEYS && engine->sounding_key[i] != index; ++i)
        ;
    if (i == LUMI_SENSOR_KEYS)
        return;
    for (; i + 1 < LUMI_SENSOR_KEYS; ++i) {
        engine->sounding_key[i] = engine->sounding_key[i + 1];
        engine->sounding_channel[i] = engine->sounding_channel[i + 1];
        engine->sounding_pressure[i] = engine->sounding_pressure[i + 1];
    }
    engine->sounding_key[i] = engine->sounding_channel[i] = 255;
    engine->sounding_pressure[i] = 0;
    if (engine->sounding_count)
        --engine->sounding_count;
}

/* Whether this key's bend is sent on its channel, by config 30. */
static int bend_owner(const lumi_keys *engine, const lumi_key_state *key, unsigned int index)
{
    unsigned int rule = engine->config.bend_owner, i;
    int best = -1;

    for (i = LUMI_SENSOR_KEYS; i-- > 0;) {
        int slot = engine->sounding_key[i];
        if (engine->sounding_channel[i] != key->channel || slot == 255)
            continue;
        if (rule == 1)
            return slot == (int)index; /* latest strike on the channel */
        if (best < 0 || (rule == 2 ? slot > best : slot < best))
            best = slot;
    }
    return (rule == 2 || rule == 3) && best == (int)index;
}

/* Whether this key sends its channel's pressure, by config 32 over the sounding
 * notes on its channel: 1 the latest struck, 2 the highest key, 3 the lowest key,
 * 5 the most pressure (the first struck on ties, none if all are 0).
 */
static int pressure_owner(const lumi_keys *engine, const lumi_key_state *key, unsigned int index)
{
    unsigned int rule = engine->config.aftertouch_mode, i, most = 0;
    unsigned int winner = 255, highest_seen = 0;

    for (i = 0; i < LUMI_SENSOR_KEYS; ++i) {
        unsigned int slot = engine->sounding_key[i];
        if (engine->sounding_channel[i] != key->channel)
            continue;
        if (rule == 1 || (rule == 3 && slot < winner)) {
            winner = slot;
        } else if (rule == 2 && slot != 255 && (!highest_seen || slot > winner)) {
            winner = slot;
            highest_seen = 1;
        } else if (rule == 5 && engine->sounding_pressure[i] > most) {
            most = engine->sounding_pressure[i];
            winner = slot;
        }
    }
    return winner == index;
}

static uint8_t lift_velocity(const lumi_key_state *key, const lumi_keys_config *config)
{
    float ratio, value, denominator;

    if (config->lift_sensitivity == 0)
        return 0;
    ratio = config->lift_sensitivity_max == 0 ? 1.0f :
            (float)config->lift_sensitivity / (float)config->lift_sensitivity_max;
    value = key->release_baseline - 0.015f;
    value = value < 0.0f ? 0.0f : value > 0.03f ? 0.03f : value;
    denominator = (0.03f - 0.015f) * ratio;
    denominator *= 0.0078125f;
    value /= denominator;
    value = value < 1.0f ? 1.0f : value > 127.0f ? 127.0f : value;
    return (uint8_t)lumi_vcvt_u32(value);
}

/* Stock uses fused index/24 + 1/48, then a separate multiply by 4095. */
static uint32_t report_x(unsigned int index)
{
    return lumi_vcvt_u32(lumi_fma((float)index, 0x1.555556p-5f, 0x1.555556p-6f) * 4095.0f);
}

/* The report frame counter: stock reads it as a signed halfword, so a count from 0x8000 on
 * is below every limit (D2). */
static int report_frames(const lumi_keys_report *report)
{
    return LUMI_FIX_D2 ? *report->frames : lumi_wrap_i16(*report->frames);
}

static void report_touch(const lumi_keys_report *report, unsigned int index,
                         uint8_t velocity, int lift)
{
    if (report == NULL || *report->api == 0 || *report->suppress != 0)
        return;
    (void)lumi_packet_large_touch(report->packet, lift ? 21u : 19u, 0, index,
                                 report_x(index), lift ? 127u : 0u, velocity);
    *report->send = 1;
    if (!lift && report_frames(report) <= 47)
        *report->frames = 0;
}

/* Ends every note sounding on the channel (LUMI_FIX_M1), with a lift velocity of 0. The key's
 * velocity 0, which no strike gives, marks it as no program's under a LittleFoot handler. */
static void end_channel(lumi_keys *engine, uint8_t channel, key_output *result)
{
    unsigned int i = 0;

    while (i < engine->sounding_count) {
        unsigned int index = engine->sounding_key[i];
        lumi_key_state *key = &engine->key[index];

        if (engine->sounding_channel[i] != channel) {
            ++i;
            continue;
        }
        emit_note(result, key, index, LUMI_KEYS_NOTE_OFF, 0);
        release_channel(&engine->channels, key->note, channel);
        key->note = 255;
        key->velocity = 0;
        silence(engine, index); /* the next entry moves to i */
    }
}

/* V7: the attack's greatest force in stock's slope units, the median ratio of stock's slope to
 * that force over the 1,862 strikes of raw-1 with a slope above 20 (docs/fixes/v2-1.md). */
#define V7_SCALE 0.168f

#if LUMI_FIX_V12
/* V12: V11's curves as the owner recalibrated them, 2026-12-01: the white keys' (keys 0 and 23
 * too) the script's cubic at 0/127 of V11's white curve; the black keys' the white keys' value
 * at the force struck at the same level of the owner's six over the 24 keys (a black key's
 * short lever gives it less force). Two starts share a count where the curve rises more than a
 * step a count: a force lies about a count from the next, so a velocity is skipped there
 * (rea/device-runs/2026-12-01/analysis/curve2.py; docs/fixes/v2-3.md). */
static const uint16_t v12_start[2][126] = {
    {63, 64, 64, 65, 66, 67, 68, 69, 70, 72, 73, 74, 75, 76,
     77, 78, 79, 80, 81, 83, 84, 85, 86, 87, 88, 90, 91, 92,
     94, 95, 96, 97, 99, 100, 102, 103, 105, 106, 107, 109, 110, 112,
     114, 116, 117, 118, 120, 123, 127, 130, 134, 138, 142, 146, 150, 154,
     161, 168, 176, 183, 190, 198, 206, 215, 223, 232, 242, 251, 262, 272,
     283, 295, 307, 321, 341, 361, 385, 417, 453, 492, 537, 588, 671, 769,
     897, 1050, 1283, 1480, 1662, 1813, 1887, 1957, 2012, 2033, 2052, 2069, 2085, 2100,
     2116, 2129, 2142, 2155, 2167, 2178, 2190, 2218, 2248, 2277, 2306, 2333, 2360, 2385,
     2410, 2435, 2458, 2481, 2504, 2526, 2547, 2568, 2589, 2609, 2628, 2647, 2666, 2684},
    {59, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71,
     72, 72, 73, 74, 75, 75, 76, 77, 77, 78, 79, 79, 80, 81,
     82, 82, 83, 84, 85, 85, 86, 87, 88, 88, 89, 90, 91, 92,
     93, 94, 94, 95, 96, 98, 99, 101, 103, 105, 108, 110, 112, 115,
     119, 123, 127, 130, 134, 138, 143, 147, 152, 156, 161, 165, 168, 171,
     174, 177, 181, 184, 190, 195, 200, 207, 215, 224, 232, 242, 257, 273,
     293, 314, 453, 661, 899, 1130, 1257, 1384, 1488, 1530, 1568, 1603, 1637, 1669,
     1700, 1730, 1758, 1786, 1811, 1837, 1863, 1927, 1997, 2059, 2108, 2156, 2203, 2249,
     2294, 2338, 2382, 2425, 2466, 2508, 2548, 2588, 2628, 2666, 2704, 2742, 2779, 2816}};
#define V11_START v12_start
#elif LUMI_FIX_V13
/* V13: V11's tables with the owner's end points, 2026-12-01: 23 to 110 V11's (the script's cubic
 * at 22/110 as heard), 1 up to the owner's softest strike (white 57.04 counts, black 74.04) and 127
 * from the loudest (white 2,673.96, black 3,373.65), the starts between in straight lines in counts
 * (rea/device-runs/2026-12-01/analysis/curve3.py; docs/fixes/v2-4.md). */
static const uint16_t v13_start[2][126] = {
    {58, 61, 64, 67, 70, 73, 76, 79, 82, 85, 88, 90, 93, 96,
     99, 102, 105, 108, 111, 114, 117, 120, 125, 131, 136, 142, 147, 153,
     162, 171, 180, 188, 197, 206, 215, 224, 233, 242, 251, 260, 269, 278,
     287, 296, 305, 314, 326, 340, 353, 366, 380, 396, 415, 434, 453, 473,
     492, 513, 533, 553, 574, 601, 636, 671, 706, 741, 784, 831, 877, 925,
     974, 1030, 1096, 1163, 1265, 1352, 1413, 1474, 1535, 1600, 1669, 1737, 1796, 1825,
     1855, 1884, 1914, 1943, 1973, 2002, 2016, 2026, 2035, 2045, 2055, 2064, 2074, 2084,
     2093, 2103, 2113, 2123, 2132, 2142, 2152, 2161, 2171, 2181, 2191, 2219, 2248, 2276,
     2304, 2333, 2361, 2389, 2418, 2446, 2475, 2503, 2531, 2560, 2588, 2616, 2645, 2673},
    {75, 77, 79, 81, 83, 85, 87, 89, 91, 93, 95, 98, 100, 102,
     104, 106, 108, 110, 112, 114, 116, 118, 123, 128, 133, 138, 143, 148,
     153, 158, 163, 168, 173, 178, 183, 189, 196, 202, 209, 216, 223, 230,
     236, 243, 250, 257, 264, 270, 275, 281, 287, 293, 299, 304, 310, 316,
     322, 332, 351, 371, 391, 411, 431, 451, 471, 490, 510, 530, 554, 592,
     629, 666, 703, 741, 778, 815, 853, 940, 1041, 1142, 1246, 1361, 1477, 1536,
     1550, 1564, 1577, 1591, 1605, 1618, 1632, 1646, 1659, 1673, 1686, 1700, 1714, 1727,
     1741, 1755, 1768, 1782, 1796, 1809, 1823, 1837, 1850, 1864, 1878, 1966, 2054, 2142,
     2230, 2318, 2406, 2494, 2582, 2669, 2757, 2845, 2933, 3021, 3109, 3197, 3285, 3373}};
#define V11_START v13_start
#elif LUMI_FIX_V11
/* V11: the force, in counts of V7's attack peak, at which velocity 2 to 127 starts: white keys
 * (keys 0 and 23 too) and black keys. The owner's "extend" of the script's 22/110 as played in
 * raw-1: each force keeps the value heard there, the strikes heard at 22 spread over 1 to 22
 * and those at 110 over 110 to 127, each end about one strike in 200
 * (rea/device-runs/2026-11-30/analysis/curve.py; docs/fixes/v2-2.md). */
static const uint16_t v11_start[2][126] = {
    {63, 65, 68, 71, 74, 76, 79, 82, 85, 87, 90, 93, 95, 98,
     101, 104, 106, 109, 112, 115, 117, 120, 125, 131, 136, 142, 147, 153,
     162, 171, 180, 188, 197, 206, 215, 224, 233, 242, 251, 260, 269, 278,
     287, 296, 305, 314, 326, 340, 353, 366, 380, 396, 415, 434, 453, 473,
     492, 513, 533, 553, 574, 601, 636, 671, 706, 741, 784, 831, 877, 925,
     974, 1030, 1096, 1163, 1265, 1352, 1413, 1474, 1535, 1600, 1669, 1737, 1796, 1825,
     1855, 1884, 1914, 1943, 1973, 2002, 2016, 2026, 2035, 2045, 2055, 2064, 2074, 2084,
     2093, 2103, 2113, 2123, 2132, 2142, 2152, 2161, 2171, 2181, 2191, 2220, 2249, 2278,
     2307, 2336, 2365, 2394, 2423, 2452, 2481, 2510, 2539, 2568, 2597, 2626, 2655, 2684},
    {72, 74, 76, 79, 81, 83, 85, 87, 90, 92, 94, 96, 98, 101,
     103, 105, 107, 109, 112, 114, 116, 118, 123, 128, 133, 138, 143, 148,
     153, 158, 163, 168, 173, 178, 183, 189, 196, 202, 209, 216, 223, 230,
     236, 243, 250, 257, 264, 270, 275, 281, 287, 293, 299, 304, 310, 316,
     322, 332, 351, 371, 391, 411, 431, 451, 471, 490, 510, 530, 554, 592,
     629, 666, 703, 741, 778, 815, 853, 940, 1041, 1142, 1246, 1361, 1477, 1536,
     1550, 1564, 1577, 1591, 1605, 1618, 1632, 1646, 1659, 1673, 1686, 1700, 1714, 1727,
     1741, 1755, 1768, 1782, 1796, 1809, 1823, 1837, 1850, 1864, 1878, 1925, 1973, 2021,
     2068, 2116, 2164, 2212, 2259, 2307, 2355, 2403, 2450, 2498, 2546, 2594, 2641, 2689}};
#define V11_START v11_start
#endif

#if LUMI_FIX_V11
/* The sensitivity at which the tables hold as they are: the owner's program sets 48. */
#define V11_SENSITIVITY 48u

/* Stock's sensitivity bend (lumi_stock_velocity.c) on 0..1 is x -> kx / (1 + (k - 1)x); bends
 * compose by multiplying their k. */
static float v11_gain(uint8_t sensitivity)
{
    float amount = (float)(127 - sensitivity), magnitude, k;

    amount = (amount + amount) / 127.0f - 1.0f;
    magnitude = amount < 0.0f ? -amount : amount;
    k = 1.0f + (magnitude * -1.9f) / (magnitude + 1.0f);
    return amount < 0.0f ? 1.0f / k : k;
}

/* The velocity: 1 and one more for every start at or below the force. Another sensitivity than
 * 48 bends the result as stock's would bend its own, relative to 48, rounded to the nearest. */
static float v11_velocity(unsigned int index, float peak, uint8_t sensitivity)
{
    const uint16_t *start = V11_START[black_key(index)];
    unsigned int lo = 0, hi = 126, mid;
    float x, gain;

    while (lo < hi) {
        mid = (lo + hi) / 2u;
        if (peak >= (float)start[mid])
            lo = mid + 1u;
        else
            hi = mid;
    }
    if (sensitivity == V11_SENSITIVITY)
        return (float)(lo + 1u);
    x = (float)lo / 126.0f;
    gain = v11_gain(sensitivity) / v11_gain(V11_SENSITIVITY);
    return (float)(uint32_t)(1.0f + 126.0f * (gain * x / (1.0f + (gain - 1.0f) * x)) + 0.5f);
}
#endif

static int strike(lumi_keys *engine, unsigned int index, key_output *result,
                  const lumi_keys_report *report)
{
    lumi_key_state *key = &engine->key[index];
    const lumi_keys_config *config = &engine->config;
    lumi_stock_velocity_result diagnostic = {0}, holdoff;
    float slope = (key->last - key->first) / 4.0f;
#if LUMI_FIX_V6
    float measure;
#endif

#if LUMI_FIX_V7
    slope = key->peak * V7_SCALE;
#endif
#if LUMI_FIX_V6
    /* V6: inside the fixed range, which a slope outside would move, and the trims with it. */
    measure = slope;
    slope = slope < key->curve.minimum ? key->curve.minimum :
            slope > key->curve.maximum ? key->curve.maximum : slope;
#endif
    if (config->fixed_velocity) {
        diagnostic.slope = slope;
        diagnostic.mapped = (float)config->fixed_velocity_value;
        diagnostic.byte = config->fixed_velocity_value;
    }
#if LUMI_FIX_V11
    else {
        diagnostic.mapped = v11_velocity(index, key->peak, config->velocity_sensitivity);
        diagnostic.byte = (uint8_t)diagnostic.mapped;
#if LUMI_FIX_V14
        /* The program's curve on V13's velocity; the diagnostic keeps V13's as mapped. */
        diagnostic.byte = lumi_keys_velocity_curve(diagnostic.byte, config->velocity_mark);
#endif
    }
#else
    else if (!lumi_stock_velocity_map(&key->curve, slope, config->velocity_sensitivity,
                                      &diagnostic)) {
        return 0;
    }
#endif
#if LUMI_FIX_V6
    diagnostic.slope = measure; /* the measure, not the range's end */
#endif
    key->velocity_diagnostic = diagnostic;
    key->velocity = diagnostic.byte;
    report_touch(report, index, key->velocity, 0);
    if (config->key_handler == LUMI_KEYS_HANDLER_LITTLEFOOT) {
        /* No note, channel or sounding entry: the program decides what sounds. */
        emit_key_edge(result, key, index, LUMI_KEYS_KEY_STRIKE, key->velocity);
    } else {
        key->note = note_number(config, index);
        key->channel = allocate_channel(&engine->channels, config, key->note);
        /* A channel taken from notes that still sound: stock sends the new note-on and no
         * note-off. Fixed: those notes end first, and their keys stay down without a note,
         * which KEY_L1's fix ends silently. Not where the mode's pool, lo..hi as the
         * allocator just set it, is one channel (single-channel mode, a range of one or
         * reversed, MPE with one member): its notes share it, as stock's (the owner,
         * 2026-11-26). */
        if (LUMI_FIX_M1 && LUMI_FIX_KEY_L1 && engine->channels.lo < engine->channels.hi &&
            engine->channels.count[key->channel] > 1)
            end_channel(engine, key->channel, result);
        sound(engine, index, key->channel);
        /* Centres the channel's bend; stock does not update bend_sent. */
        if (config->glide && bend_owner(engine, key, index)) {
            emit_bend(result, key, index, 0x2000);
            if (LUMI_FIX_H4)
                key->bend_sent = 0x2000;
        } else if (LUMI_FIX_H5) {
            key->bend_sent = 0xFFFF; /* nothing of this key's is on its channel */
        }
        emit_note(result, key, index, LUMI_KEYS_NOTE_ON, key->velocity);
    }
    key->state = LUMI_KEYS_HELD;
    key->pressure_sent = key->pressure_peak = 0;
    key->output_ticks = 0;
    /* Stock calls the same adaptive mapper at sensitivity 100 even in fixed
     * velocity mode, to initialise its held-event holdoff counter.
     */
    if (!lumi_stock_velocity_map(&key->curve, slope, 100, &holdoff))
        return 0;
    key->held_ticks = lumi_wrap_i16(-130 - (int64_t)lumi_vcvt_i32(holdoff.mapped));
    return 1;
}

static void release_expression(lumi_keys *engine, unsigned int index)
{
    lumi_key_state *key = &engine->key[index];
    int black = black_key(index);
    float high = black ? 3800.0f : 3400.0f, low = black ? 3500.0f : 2100.0f;
    float peak = key->peak_signal, calibration = key->pressure_calibration;
    /* The channel's pressure passes to another key (H7). */
    int owned = LUMI_FIX_H7 && engine->config.aftertouch_mode != 0 && engine->config.midi_mode != 2 &&
                pressure_owner(engine, key, index);

    /* A plausible full press moves the pressure calibration toward its peak. */
    if (peak > calibration - 400.0f && peak > low && peak < high) {
        float rate = peak < calibration ? 0.1f : 0.5f;
        key->peak_signal = 2100.0f;
        key->pressure_calibration = lumi_fma(peak, rate, (1.0f - rate) * calibration);
    }
    key->glide_window = 800.0f;
    key->recentre_count = 100;
    key->position_rate = key->pressure_rate = key->recentre_pressure = 0.0f;
    key->side_delta = key->position = key->glide = 0.0f;
    key->glide_state = 0;
    key->contact = 0;
    /* The channel's bend passes to another key: that key sends its own. */
    if (LUMI_FIX_H5 && bend_owner(engine, key, index)) {
        unsigned int i;

        for (i = 0; i < engine->sounding_count; ++i)
            if (engine->sounding_channel[i] == key->channel)
                engine->key[engine->sounding_key[i]].bend_sent = 0xFFFF;
    }
    silence(engine, index);
    /* That key sends its own, whatever it sent before: 0xFF is no pressure byte. */
    if (owned) {
        unsigned int i;

        for (i = 0; i < engine->sounding_count; ++i)
            if (engine->sounding_channel[i] == key->channel)
                engine->key[engine->sounding_key[i]].pressure_sent = 0xFF;
    }
}

static int pass_zero(lumi_keys *engine, unsigned int index, const lumi_sensor_pair *pair,
                      key_output *result, const lumi_keys_report *report)
{
    lumi_key_state *key = &engine->key[index];
    int black = black_key(index);

    /* Stock shapes both side signals and stores results that nothing reads (V4). */
    if (!LUMI_FIX_V4) {
        key->sensor_transform[0] = lumi_stock_transform(pair->side[0], black, NULL);
        key->sensor_transform[1] = lumi_stock_transform(pair->side[1], black, NULL);
    }
    if (!update_signals(key, pair))
        return 0;
    if (empty(pair, key)) {
#if LUMI_FIX_V7_V8_STATE
        /* V8: a sounding key whose phase 2 still reads above 10 is not quiet. As in stock's frames
         * with a side present, the count starts again and a pending release waits; unlike them,
         * pass one sends nothing for it. */
        if (LUMI_FIX_V8 && key->state >= LUMI_KEYS_HELD && pair->later > 10.0f) {
            key->state = LUMI_KEYS_HELD;
            key->quiet_count = 0;
            return 1;
        }
#endif
        if (key->state == LUMI_KEYS_HELD) {
            if (++key->quiet_count > 48)
                key->state = LUMI_KEYS_RELEASE_PENDING;
        } else if (key->state == LUMI_KEYS_RELEASE_PENDING) {
            uint8_t lift = lift_velocity(key, &engine->config);
            report_touch(report, index, lift, 1);
            /* A note struck before a handler change still ends as a note. Stock ends a key
             * struck under the LittleFoot handler as note 255 after one; fixed, it has no
             * note to end. A key whose note M1 ended is no program's: it ends silently. */
            if (engine->config.key_handler == LUMI_KEYS_HANDLER_LITTLEFOOT && key->note == 255 &&
                (!LUMI_FIX_M1 || key->velocity != 0)) {
                emit_key_edge(result, key, index, LUMI_KEYS_KEY_LIFT, lift);
            } else if (!LUMI_FIX_KEY_L1 || key->note != 255) {
                emit_note(result, key, index, LUMI_KEYS_NOTE_OFF, lift);
                release_channel(&engine->channels, key->note, key->channel);
            }
            key->note = 255;
            release_expression(engine, index);
            key->state = LUMI_KEYS_IDLE;
            key->filtered = key->onset_pressure = 0.0f;
        } else if (key->state == LUMI_KEYS_ATTACK) {
            reset_attack(key);
            key->state = LUMI_KEYS_IDLE;
        }
    } else if (key->state == LUMI_KEYS_IDLE) {
        reset_attack(key);
        key->state = LUMI_KEYS_ATTACK;
#if LUMI_FIX_V7
        key->peak = frame_force(pair);
#endif
    } else if (key->state == LUMI_KEYS_ATTACK) {
#if LUMI_FIX_V7
        float force = frame_force(pair);

        if (force > key->peak)
            key->peak = force;
#endif
        if (key->attack_count <= 4) {
            if (key->attack_count == 0)
                key->first = key->filtered;
            else if (key->attack_count == 4)
                key->last = key->filtered;
            if (++key->attack_count <= 4)
                return 1;
        }
        return strike(engine, index, result, report);
    }
    return 1;
}

/* Held-frame inputs; the filter states are their values before this frame. */
typedef struct {
    float side[2], delta, pressure;
    float position, last_pressure, position_rate, pressure_rate;
} held_input;

static float blend(float state, float keep, float value, float take)
{
    return lumi_fma(value, take, state * keep);
}

static float side_gain(float side, float limit)
{
    float excess = side - 2600.0f, gain;

    if (!(excess < 1000.0f))
        excess = 1000.0f;
    gain = limit / excess;
    return gain < 0.3f ? 0.3f : gain > 1.0f ? 1.0f : gain;
}

/* Follows the slow drift of the across-key position, so that a deliberate
 * slide can be measured against it.
 */
static void track_glide(lumi_key_state *key, unsigned int index, const held_input *in)
{
    const float x = in->position, d = in->delta, p = in->pressure, c = key->glide_centre;
    const float g = lumi_abs(in->position_rate), v = in->pressure_rate;
    int black = black_key(index), edge = edge_key(index);
    int returning = (c < 0.0f && x > c) || (c > 0.0f && x < c);
    float w, base, error, threshold, centre, speed;

    if (d < c - 150.0f) {
        if (d < key->range[0])
            key->range[0] = d;
        if (key->range[0] < key->extreme[0])
            key->extreme[0] = key->range[0];
    }
    if (d > c + 150.0f) {
        if (d > key->range[1])
            key->range[1] = d;
        if (key->range[1] > key->extreme[1])
            key->extreme[1] = key->range[1];
    }
    w = (p * (black ? -1.32e-4f : -1.19e-5f)) * p;
    w = lumi_fma(p, black ? 1.18f : 0.703f, w);
    w = lumi_fma(p, (p * (black ? -4.47e-8f : -4.76e-8f)) * p, w);
    if (!(w > 200.0f))
        w = 200.0f;
    if (p < 1000.0f)
        w = 1000.0f;
    if ((index == 0 && x - c < 0.0f) || (index == LUMI_SENSOR_KEYS - 1 && x - c > 0.0f))
        w /= 1.15f;
    key->glide_window = w;
    if (in->side[1] > 2600.0f)
        key->glide_gain[1] = side_gain(in->side[1], black ? 400.0f : 200.0f);
    if (in->side[0] > 2600.0f)
        key->glide_gain[0] = side_gain(in->side[0], black ? 400.0f : 200.0f);
    key->glide_state = 2;
    base = key->glide_baseline;
    error = lumi_abs(x - base);
    threshold = black ? w * 0.25f : edge ? w * 0.5f : w / 1.3f;
    if (black && in->last_pressure > 2750.0f) {
        float limit = lumi_fma(in->last_pressure, -0.58f, 2298.0f);
        if (!(limit > 20.0f))
            limit = 20.0f;
        error = error < -limit ? -limit : error > limit ? limit : error;
        if (returning && limit < lumi_abs(c))
            key->glide_centre = blend(c, 0.9f, x, 0.1f);
    }
    if (g < 0.5f && lumi_abs(v) < 0.75f && w / 3.0f > error)
        key->glide_baseline = blend(base, 0.998f, x, 0.002f);
    base = key->glide_baseline;
    centre = key->glide_centre - base;
    if (centre > 150.0f)
        key->glide_centre = base + 150.0f;
    if (centre < -150.0f)
        key->glide_centre = base - 150.0f;
    if (!(returning && (!edge || v <= -8.0f)) &&
        (error > threshold || lumi_abs(x) > 1000.0f || (g > 48.0f && v > -6.0f)))
        return;
    centre = key->glide_centre;
    speed = lumi_abs(v);
    if (speed > 16.0f) {
        key->glide_centre = blend(centre, 0.5f, x, 0.5f);
    } else if (speed > 4.0f) {
        key->glide_centre = blend(centre, 0.9f, x, 0.1f);
    } else if (speed > 2.0f) {
        key->glide_centre = blend(centre, 0.95f, x, 0.05f);
    } else {
        float distance = lumi_abs(x - c);
        if (distance < w * 0.125f)
            key->glide_centre = blend(centre, 0.99f, x, 0.01f);
        else if (distance < w * 0.25f)
            key->glide_centre = blend(centre, 0.997f, x, 0.003f);
        else if (distance < w * 0.5f)
            key->glide_centre = blend(centre, 0.9995f, x, 0.0005f);
    }
}

static uint8_t pressure_byte(const lumi_keys_config *config, const lumi_key_state *key,
                             unsigned int index, float delta)
{
    int edge = config->board_variant == 7 && edge_key(index);
    float scale = config->pressure_sensitivity_max == 0 ? 1.0f :
                  (float)config->pressure_sensitivity / (float)config->pressure_sensitivity_max;
    float p = key->pressure_signal, reference = key->pressure_reference;
    float peak = (float)key->pressure_peak, top, value;

    if (!config->pressure || scale == 0.0f)
        return 0;
    /* On variant 7 the edge keys correct their calibration for the tilt. */
    if (edge)
        top = 0.92f * ((index == 0 ? delta * 0.123f : delta * -0.123f) + key->pressure_calibration);
    else
        top = key->pressure_calibration * 0.97f;
    top *= scale;
    if (!edge && key->onset_pressure > top)
        top = key->onset_pressure + 64.0f;
    if (reference < p) {
        float span = top - reference;
        value = span == 0.0f ? peak : peak + ((127.0f - peak) * (p - reference)) / span;
    } else {
        float span = reference - 1024.0f;
        value = span == 0.0f ? 0.0f : ((p - 1024.0f) * peak) / span + 0.0f;
    }
    value = value < 0.0f ? 0.0f : value > 127.0f ? 127.0f : value;
    return (uint8_t)lumi_vcvt_u32(value);
}

/* Glide in -1..1: the position relative to the tracked centre, beyond a dead
 * zone that widens with the window and with the number of sounding notes.
 */
static float glide_fraction(const lumi_keys *engine, const lumi_key_state *key, unsigned int index)
{
    float w = key->glide_window, quarter = (w / 100.0f) * 25.0f;
    float v = lumi_abs(key->pressure_rate), g = lumi_abs(key->position_rate);
    float y = key->position - key->glide_centre, below = quarter - w, above = w - quarter;
    float divisor, margin, top, bottom, span;

    divisor = lumi_fma(-v, 32.0f, 4.0f);
    divisor = divisor < 3.0f ? 3.0f : divisor > 4.0f ? 4.0f : divisor;
    divisor = lumi_fma(-(float)engine->sounding_count, 0.1f, divisor);
    if (!(divisor > 2.0f))
        divisor = 2.0f;
    margin = black_key(index) ? 100.0f : 150.0f;
    if (w / divisor > margin)
        margin = w / divisor;
    if (v < 2.0f && g > 32.0f) {
        float damping = (g - 16.0f) * 0.0625f;
        margin /= damping < 1.0f ? 1.0f : damping > 4.0f ? 4.0f : damping;
    }
    if (index == 0) {
        if (y < 0.0f)
            below *= 0.9f;
        else
            margin *= 1.2f;
    } else if (index == LUMI_SENSOR_KEYS - 1) {
        if (y > 0.0f)
            above *= 0.9f;
        else
            margin *= 1.2f;
    }
    top = lumi_fma(above - margin, key->glide_gain[1], margin);
    bottom = lumi_fma(margin + below, key->glide_gain[0], -margin);
    if (y < bottom)
        y = bottom;
    else if (y > top)
        y = top;
    if (margin >= lumi_abs(y))
        return 0.0f;
    if (y > margin) {
        span = top - margin;
        return span == 0.0f ? 0.0f : (y - margin) / span + 0.0f;
    }
    if (y < -margin) {
        span = -margin - bottom;
        return span == 0.0f ? -1.0f : (y - bottom) / span - 1.0f;
    }
    return y; /* NaN only */
}

static uint16_t bend_value(const lumi_keys_config *config, float glide)
{
    int range = config->bend_range < 1 ? 1 : config->bend_range;
    int semitones = config->glide_semitones < range ? config->glide_semitones : range;
    float step = 4095.0f / (float)range;
    float low = lumi_fma(-step, (float)semitones, 8192.0f);
    float high = lumi_fma(step, (float)semitones, 8192.0f);
    int32_t value = lumi_vcvt_i32(lumi_fma((high - low) * lumi_fma(glide, 2.0f, 1.0f), 0.5f, low));

    return (uint16_t)(value < 0 ? 0 : value > 16383 ? 16383 : value);
}

static int expression_finite(const lumi_key_state *key)
{
    const float values[] = {key->position, key->position_rate, key->pressure_rate,
                            key->glide_centre, key->glide_baseline, key->glide_window,
                            key->glide_gain[0], key->glide_gain[1], key->glide,
                            key->pressure_reference, key->peak_signal};
    unsigned int i;

    for (i = 0; i < sizeof values / sizeof values[0]; ++i)
        if (!lumi_finite(values[i]))
            return 0;
    return 1;
}

static int held_frame(lumi_keys *engine, unsigned int index, const lumi_sensor_pair *pair,
                        key_output *result, const lumi_keys_report *report)
{
    lumi_key_state *key = &engine->key[index];
    const lumi_keys_config *config = &engine->config;
    const float p = key->pressure_signal, s0 = pair->side[0], s1 = pair->side[1];
    const held_input in = {{s0, s1}, s1 - s0, p, key->position, key->last_pressure,
                           key->position_rate, key->pressure_rate};
    /* Board variant 7 only: a first press above 1800 on an edge key ends the
     * post-strike holdoff at once.
     */
    int onset = edge_key(index) && config->board_variant == 7 && key->onset_pressure < 1.0f;
    unsigned int i;
    uint16_t bend;

    key->state = LUMI_KEYS_HELD;
    key->quiet_count = 0;
    key->held_ticks = lumi_wrap_i16((int64_t)key->held_ticks + 1);
    key->contact |= (uint8_t)((p > 1200.0f && s0 > 250.0f && s1 > 250.0f) ||
                              (s0 > 500.0f && s1 > 250.0f) || (s0 > 250.0f && s1 > 500.0f));
    key->side_delta = in.delta;
    if ((p > 800.0f || (s0 > 250.0f && s1 > 250.0f)) && key->contact) {
        if (key->held_ticks < 0 || key->glide_state == 0) {
            key->glide_centre = key->glide_baseline = key->range[0] = key->range[1] = in.delta;
            key->recentre_pressure = p;
            key->glide_state = key->recentre_count < 0;
            key->recentre_count = lumi_wrap_i16((int64_t)key->recentre_count - 1);
        } else {
            track_glide(key, index, &in);
        }
    }
    key->position_rate = blend(in.position_rate, 0.5f, in.delta - in.position, 0.5f);
    key->position = blend(in.position, 0.9f, in.delta, 0.1f);
    key->pressure_rate = blend(in.pressure_rate, 0.9f, p - in.last_pressure, 0.1f);
    key->last_pressure = p;
    if (p > key->peak_signal)
        key->peak_signal = p;

    if (onset && p > 1800.0f)
        key->held_ticks = 20;
    else if (key->held_ticks < 0)
        return expression_finite(key); /* no expression output during the holdoff */
    if (key->onset_pressure < 1.0f)
        key->onset_pressure = key->pressure_reference = p;

    key->pressure = pressure_byte(config, key, index, in.delta);
    if (LUMI_FIX_KEY_L3 || index >= 1)
        engine->littlefoot_pressure[index] = key->pressure;
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
        if (engine->sounding_key[i] == index) {
            engine->sounding_pressure[i] = key->pressure;
            break;
        }
    if (report != NULL && *report->api != 0 && config->aftertouch_mode != 4 &&
        *report->suppress == 0 && report_frames(report) > 47) {
        (void)lumi_packet_large_pressure(report->packet, index, report_x(index),
                                         (uint32_t)key->pressure << 1);
        *report->send = 1;
    }
    key->glide = key->glide_state == 2 ? glide_fraction(engine, key, index) : 0.0f;
    if (!expression_finite(key))
        return 0;
    bend = bend_value(config, key->glide);
    if (config->key_handler == LUMI_KEYS_HANDLER_LITTLEFOOT) {
        /* One press and one move callback per 20 held frames; c2.2.0's native program
         * (LUMI_NATIVE_FRAME_RATE) takes them every frame. */
        if (LUMI_NATIVE_FRAME_RATE ? key->held_ticks >= 0 : key->held_ticks > 19) {
            emit_callback(result, index, LUMI_KEYS_KEY_PRESS, key->pressure, key->velocity);
            emit_callback(result, index, LUMI_KEYS_KEY_MOVE, bend, key->pressure);
            key->held_ticks = 0;
        }
    } else if ((key->output_ticks = (uint16_t)(key->output_ticks + 1)) >
               3 * engine->sounding_count + 7) {
        /* Output is thinned more as more notes sound. */
        if (config->pressure && key->pressure_sent != key->pressure) {
            int sent = 1;

            /* In midi_mode 2 channel pressure is the frame's instead. A key struck under the
             * LittleFoot handler has no note: stock sends its pressure for note 255. */
            if (config->aftertouch_mode == 0) {
                if (!LUMI_FIX_KEY_L1 || key->note != 255)
                    emit(result, index, LUMI_KEYS_POLY_PRESSURE, 0xA0u | key->channel, key->note,
                         key->pressure);
            } else if (config->midi_mode != 2) {
                /* Stock records the pressure of a key that does not send its channel's as
                 * sent. Fixed (H7): it records nothing, and sends once it is the one (mode 4
                 * has none). */
                if (pressure_owner(engine, key, index))
                    emit(result, index, LUMI_KEYS_CHANNEL_PRESSURE, 0xD0u | (key->channel & 15u),
                         key->pressure & 0x7Fu, 0);
                else
                    sent = !LUMI_FIX_H7 || config->aftertouch_mode == 4;
            }
            if (sent)
                key->pressure_sent = key->pressure;
        }
        if (config->glide && key->bend_sent != bend) {
            /* Stock records the bend of a key that does not own it as sent. Fixed: nothing
             * of that key's is sent, so it sends its bend once it owns the channel's. */
            if (bend_owner(engine, key, index)) {
                emit_bend(result, key, index, bend);
                key->bend_sent = bend;
            } else if (!LUMI_FIX_H5) {
                key->bend_sent = bend;
            }
        }
        key->output_ticks = 0;
    }
    if (key->pressure_peak < key->pressure) {
        key->pressure_peak = key->pressure;
        key->pressure_reference = p;
    }
    return 1;
}

static int validate_run(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                         const lumi_keys_report *report)
{
#ifndef LUMI_DEVICE
    unsigned int i;
#endif
    int status;

    if (engine == NULL || pairs == NULL)
        return LUMI_KEYS_INVALID;
    if (report != NULL && (report->packet == NULL || report->frames == NULL || report->send == NULL ||
                           report->api == NULL || report->suppress == NULL))
        return LUMI_KEYS_INVALID;
    status = check_config(&engine->config);
    if (LUMI_FIX_KEYS_CONFIG && status == LUMI_KEYS_INVALID) {
        clamp_config(&engine->config);
        status = LUMI_KEYS_OK;
    }
    if (status != LUMI_KEYS_OK)
        return status;
#ifndef LUMI_DEVICE
    /* The pairs are the decoder's own output and the states the engine's own: not checked
     * on the device. */
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
        if (!valid_pair(&pairs[i]) || engine->key[i].state > LUMI_KEYS_RELEASE_PENDING)
            return LUMI_KEYS_INVALID;
#endif
    return LUMI_KEYS_OK;
}

/* Fails with LUMI_KEYS_NUMERIC; under LUMI_FIX_KEYS_NUMERIC, with the key above it. */
static int run_pairs(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                       key_output *output, const lumi_keys_report *report)
{
    unsigned int i;

    for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
        if (!pass_zero(engine, i, &pairs[i], output, report))
            return LUMI_FIX_KEYS_NUMERIC ? LUMI_KEYS_NUMERIC + (int)(i << 8) : LUMI_KEYS_NUMERIC;
    for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
        if (engine->key[i].state >= LUMI_KEYS_HELD && !empty(&pairs[i], &engine->key[i]) &&
            !held_frame(engine, i, &pairs[i], output, report))
            return LUMI_FIX_KEYS_NUMERIC ? LUMI_KEYS_NUMERIC + (int)(i << 8) : LUMI_KEYS_NUMERIC;
    /* Every frame, the highest pressure byte of any key, including the last
     * value of keys already released.
     */
    if (engine->config.key_handler == LUMI_KEYS_HANDLER_APP_DEFAULT && engine->config.midi_mode == 2 &&
        engine->config.aftertouch_mode != 0 && engine->config.aftertouch_mode != 4) {
        uint8_t highest = 0;
        if (LUMI_FIX_KEY_L2) {
            /* Of the sounding notes only, and only a value that was not the last one sent. */
            for (i = 0; i < engine->sounding_count; ++i)
                if (engine->sounding_pressure[i] > highest)
                    highest = engine->sounding_pressure[i];
        } else {
            for (i = 0; i < LUMI_SENSOR_KEYS; ++i)
                if (engine->key[i].pressure > highest)
                    highest = engine->key[i].pressure;
        }
        if (!LUMI_FIX_KEY_L2 || engine->frame_pressure != highest + 1u) {
            if (LUMI_FIX_KEY_L2)
                engine->frame_pressure = (uint8_t)(highest + 1u);
            emit(output, LUMI_KEYS_NO_KEY, LUMI_KEYS_CHANNEL_PRESSURE,
                 0xD0u | ((engine->config.channel - 1u) & 15u), highest, 0);
        }
    }
    ++engine->frame;
    return LUMI_KEYS_OK;
}

/* A key whose filter, curve or expression state is no longer finite (LUMI_FIX_KEYS_NUMERIC;
 * the replica stops the application there). A struck key ends as pass_zero ends one: lift
 * report, note-off or keyLift, channel given back; the lift velocity of a baseline that is
 * not a number is 0. The key is then as lumi_keys_init leaves it. The frame ends there:
 * the keys it had not reached go on in the next, as after a frame that never came. */
static __attribute__((noinline)) int reset_key(lumi_keys *engine, key_output *output,
                                               const lumi_keys_report *report, unsigned int index)
{
    lumi_key_state *key = &engine->key[index];
    uint8_t *byte = (uint8_t *)key;
    size_t i;

    if (key->state >= LUMI_KEYS_HELD) {
        uint8_t lift = lift_velocity(key, &engine->config);

        report_touch(report, index, lift, 1);
        if (engine->config.key_handler == LUMI_KEYS_HANDLER_LITTLEFOOT && key->note == 255 &&
            (!LUMI_FIX_M1 || key->velocity != 0)) {
            emit_key_edge(output, key, index, LUMI_KEYS_KEY_LIFT, lift);
        } else if (!LUMI_FIX_KEY_L1 || key->note != 255) {
            emit_note(output, key, index, LUMI_KEYS_NOTE_OFF, lift);
            release_channel(&engine->channels, key->note, key->channel);
        }
        release_expression(engine, index);
    }
    for (i = 0; i < sizeof *key; ++i)
        byte[i] = 0;
    init_key(key, index);
    ++engine->frame;
    return LUMI_KEYS_OK;
}

int lumi_keys_step_pairs_report(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                                  uint32_t timestamp_us, lumi_keys_result *result,
                                  const lumi_keys_report *report)
{
    lumi_keys next;
    lumi_keys_result pending = {0};
    key_output output = {&pending, NULL, {0}};
    int status;

    if (result == NULL)
        return LUMI_KEYS_INVALID;
    if ((status = validate_run(engine, pairs, report)) != LUMI_KEYS_OK)
        return status;
    next = *engine;
    pending.frame = next.frame + 1;
    pending.timestamp_us = timestamp_us;
    status = run_pairs(&next, pairs, &output, report);
    if (LUMI_FIX_KEYS_NUMERIC && status != LUMI_KEYS_OK)
        status = reset_key(&next, &output, report, (unsigned int)status >> 8);
    if (status != LUMI_KEYS_OK)
        return status;
    next.frame = pending.frame;
    *engine = next;
    *result = pending;
    return LUMI_KEYS_OK;
}

int lumi_keys_run_pairs(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                         const lumi_keys_report *report, const lumi_keys_sink *sink)
{
    key_output output = {NULL, sink, {0}};
    int status;

    if (sink == NULL || sink->emit == NULL)
        return LUMI_KEYS_INVALID;
    if ((status = validate_run(engine, pairs, report)) != LUMI_KEYS_OK)
        return status;
    status = run_pairs(engine, pairs, &output, report);
    if (LUMI_FIX_KEYS_NUMERIC && status != LUMI_KEYS_OK)
        status = reset_key(engine, &output, report, (unsigned int)status >> 8);
    return status;
}

int lumi_keys_step_pairs(lumi_keys *engine, const lumi_sensor_pair pairs[LUMI_SENSOR_KEYS],
                          uint32_t timestamp_us, lumi_keys_result *result)
{
    return lumi_keys_step_pairs_report(engine, pairs, timestamp_us, result, NULL);
}

int lumi_keys_step(lumi_keys *engine, const lumi_sensor_frame *frame,
                   uint32_t timestamp_us, lumi_keys_result *result)
{
    lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];
    if (engine == NULL || !lumi_sensor_decode(frame, engine->reference, pairs))
        return LUMI_KEYS_INVALID;
    return lumi_keys_step_pairs(engine, pairs, timestamp_us, result);
}
