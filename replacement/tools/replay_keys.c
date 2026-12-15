/* Host-only bridge for replay_keys.py. Consumes numeric stdin, prints JSONL.
 * Compiled from the SAME core used by the C tests; no second Python detector.
 */
#include "lumi_keys.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    static const char *const kinds[] = {"note_on", "note_off", "pitch_bend", "poly_pressure",
                                        "channel_pressure", "key_strike", "key_press",
                                        "key_move", "key_lift"};
    lumi_keys engine;
    lumi_keys_config config;
    lumi_keys_result result;
    lumi_sensor_frame frame;
    float reference[3];
    int fields[25], status;
    unsigned int frames, timestamp, value, n, phase, slot, i;
    unsigned long selected;
    char *end;

    if (argc != 2)
        return 2;
    selected = strtoul(argv[1], &end, 10);
    if (*end != '\0' || selected >= 24)
        return 2;
    for (i = 0; i < 3; ++i)
        if (scanf("%f", &reference[i]) != 1)
            return 2;
    for (i = 0; i < 25; ++i)
        if (scanf("%d", &fields[i]) != 1 || fields[i] < -128 || fields[i] > 255)
            return 2;
    for (i = 0; i < 25; ++i)
        if ((i < 7 || i > 9) && fields[i] < 0)
            return 2;
    for (i = 7; i <= 9; ++i)
        if (fields[i] > 127)
            return 2;
    config.midi_mode = (uint8_t)fields[0];
    config.channel = (uint8_t)fields[1];
    config.velocity_sensitivity = (uint8_t)fields[2];
    config.fixed_velocity = (uint8_t)fields[3];
    config.fixed_velocity_value = (uint8_t)fields[4];
    config.lift_sensitivity = (uint8_t)fields[5];
    config.lift_sensitivity_max = (uint8_t)fields[6];
    config.octave = (int8_t)fields[7];
    config.transpose = (int8_t)fields[8];
    config.topology_octave = (int8_t)fields[9];
    config.chord = (uint8_t)fields[10];
    config.arpeggiator = (uint8_t)fields[11];
    config.board_variant = (uint8_t)fields[12];
    config.pressure = (uint8_t)fields[13];
    config.glide = (uint8_t)fields[14];
    config.pressure_sensitivity = (uint8_t)fields[15];
    config.pressure_sensitivity_max = (uint8_t)fields[16];
    config.aftertouch_mode = (uint8_t)fields[17];
    config.bend_range = (uint8_t)fields[18];
    config.glide_semitones = (uint8_t)fields[19];
    config.bend_owner = (uint8_t)fields[20];
    config.key_handler = (uint8_t)fields[21];
    config.channel_end = (uint8_t)fields[22];
    config.mpe_members = (uint8_t)fields[23];
    config.mpe_zone = (uint8_t)fields[24];
    status = lumi_keys_init(&engine, &config, reference);
    if (status != LUMI_KEYS_OK) {
        fprintf(stderr, "engine init status %d (unsupported features are not approximated)\n", status);
        return 2;
    }
    if (scanf("%u", &frames) != 1 || frames > 1000000)
        return 2;
    for (n = 0; n < frames; ++n) {
        const lumi_key_state *key;
        if (scanf("%u", &timestamp) != 1)
            return 2;
        for (phase = 0; phase < 3; ++phase)
            for (slot = 0; slot < 48; ++slot) {
                if (scanf("%u", &value) != 1 || value > 4095)
                    return 2;
                frame.sample[phase][slot] = (uint16_t)value;
            }
        status = lumi_keys_step(&engine, &frame, timestamp, &result);
        if (status != LUMI_KEYS_OK) {
            fprintf(stderr, "frame %u: engine status %d\n", n + 1, status);
            return 2;
        }
        key = &engine.key[selected];
        printf("{\"frame\":%u,\"timestamp_us\":%u,\"events\":[", result.frame, result.timestamp_us);
        for (i = 0; i < result.count; ++i) {
            const lumi_keys_event *event = &result.event[i];
            printf("%s{\"key\":%u,\"kind\":\"%s\",\"midi\":[%u,%u,%u],\"value\":[%u,%u],"
                   "\"slope\":%.9g,\"mapped_velocity\":%.9g}", i ? "," : "", event->key,
                   kinds[event->kind], event->midi[0], event->midi[1], event->midi[2],
                   event->value[0], event->value[1], event->slope, event->mapped_velocity);
        }
        printf("],\"key\":{\"index\":%lu,\"raw_pair\":[", selected);
        for (phase = 0; phase < 3; ++phase)
            printf("%s[%u,%u]", phase ? "," : "", frame.sample[phase][selected * 2],
                   frame.sample[phase][selected * 2 + 1]);
        printf("],\"state\":%u,\"attack_count\":%u,\"quiet_count\":%u,\"held_ticks\":%d,"
               "\"filtered\":%.9g,\"first\":%.9g,\"last\":%.9g,\"slope\":%.9g,"
               "\"mapped_velocity\":%.9g,\"velocity\":%u,\"pressure_signal\":%.9g,"
               "\"release_baseline\":%.9g,\"history_min\":%.9g,\"history_max\":%.9g,"
               "\"pressure\":%u,\"position\":%.9g,\"glide_centre\":%.9g,\"glide\":%.9g}}\n",
               key->state, key->attack_count, key->quiet_count, key->held_ticks, key->filtered,
               key->first, key->last, key->velocity_diagnostic.slope, key->velocity_diagnostic.mapped,
               key->velocity, key->pressure_signal, key->release_baseline,
               key->curve.minimum, key->curve.maximum, key->pressure, key->position,
               key->glide_centre, key->glide);
    }
    return 0;
}
