#include "lumi_clock.h"

#include "lumi_f32.h"
#include "lumi_fix.h"

#define CLOCK_TICKS_PER_MINUTE 4800000.0f /* 10 kHz x 60 x 8, for tempo x 8 */
#define PULSE_UNITS 25000u                /* K1: a pulse in ticks x tempo */

static void push(const lumi_event_queue *events, uint32_t id, uint32_t a)
{
    events->push(events->context, id, a, 0, 0);
}

void lumi_clock_init(lumi_clock *clock)
{
    clock->external = 0;
    clock->tempo8 = 960;
    clock->beats_per_bar = 4;
    clock->pulse = 0;
    clock->sixteenth = 0;
    clock->beats = 0;
    clock->beat = 0;
    clock->ticks = 0;
    clock->sum = 0;
    clock->period = 208;
    clock->stopped = 0;
    if (LUMI_FIX_K1)
        clock->carry = 0;
}

/* K1: the ticks until the next internal pulse is due, the carry counted. */
static uint32_t due(const lumi_clock *clock)
{
    uint32_t tempo = clock->tempo8 >> 3;

    return (PULSE_UNITS - clock->carry + tempo - 1u) / tempo;
}

void lumi_clock_tick(lumi_clock *clock)
{
    ++clock->ticks;
}

void lumi_clock_pulse(lumi_clock *clock, const lumi_event_queue *events)
{
    uint8_t bar = clock->beats_per_bar;
    float beat;

    clock->sum += clock->ticks;
    clock->ticks = 0;
    clock->pulse = (int8_t)(uint8_t)(clock->pulse + 1);
    if (clock->pulse <= 5)
        return;
    push(events, LUMI_CLOCK_EVENT_SIXTEENTH, (uint8_t)(clock->sixteenth + (clock->beat << 2)));
    clock->sixteenth = (uint8_t)(clock->sixteenth + 1);
    if (clock->sixteenth == 4) {
        if (clock->external) {
            beat = (float)clock->sum / 24.0f;
            clock->sum = 0;
            clock->period = lumi_vcvt_u32(beat * 0.25f);
            clock->tempo8 = (uint16_t)lumi_vcvt_u32(CLOCK_TICKS_PER_MINUTE / (beat * 24.0f));
        }
        push(events, LUMI_CLOCK_EVENT_BEAT, (uint8_t)clock->beat);
        clock->beats = (uint16_t)(clock->beats + 1);
        clock->beat = (uint16_t)(clock->beat + 1);
        if (clock->beat == bar) {
            clock->beat = 0;
            /* Cortex-M's udiv gives 0 for a divisor of 0. */
            push(events, LUMI_CLOCK_EVENT_BAR, (uint8_t)(bar ? clock->beats / bar : 0));
        }
        clock->sixteenth = 0;
    }
    clock->pulse = 0;
}

void lumi_clock_ms(lumi_clock *clock, const lumi_event_queue *events)
{
    uint32_t tempo = clock->tempo8 >> 3, units;

    if (!clock->external && clock->period <= clock->ticks) {
        /* K1: what the pulse came late by shortens the next one. More than a
         * pulse late (a tempo change, the clock back from external), nothing
         * is carried.
         */
        if (LUMI_FIX_K1 && tempo != 0) {
            units = clock->ticks < 2 * PULSE_UNITS ? clock->ticks * tempo + clock->carry : 0;
            clock->carry = units >= PULSE_UNITS && units < 2 * PULSE_UNITS ? (uint16_t)(units - PULSE_UNITS) : 0;
            clock->period = due(clock);
        }
        lumi_clock_pulse(clock, events);
    }
}

void lumi_clock_tempo(lumi_clock *clock, lumi_config_table *table)
{
    int32_t tempo;
    uint16_t tempo8;

    if (clock->external) {
        /* K7: to the nearest. */
        lumi_config_table_set(table, 26, (int32_t)(((uint32_t)clock->tempo8 + (LUMI_FIX_K7 ? 4 : 3)) >> 3));
        return;
    }
    tempo = lumi_config_table_value(table, 26);
    tempo8 = (uint16_t)((uint32_t)tempo << 3);
    clock->tempo8 = tempo8;
    if (LUMI_FIX_K1 && tempo8 >> 3 != 0) {
        clock->period = due(clock);
        return;
    }
    clock->period = (uint16_t)lumi_vcvt_u32(CLOCK_TICKS_PER_MINUTE / ((float)(int32_t)tempo8 * 24.0f));
}

int lumi_clock_message(lumi_clock *clock, uint8_t status, uint8_t data1, uint8_t data2,
                       const lumi_event_queue *events)
{
    uint32_t position, bars;
    uint8_t bar = clock->beats_per_bar, sixteenth;

    switch (status) {
    case 0xF2:
        /* Quarter notes, as stock counts them. K2: sixteenths, the position's
         * own counted as stock counts a quarter note's last.
         */
        position = data1 | (uint32_t)data2 << 7;
        sixteenth = 3;
        if (LUMI_FIX_K2) {
            sixteenth = position & 3;
            position >>= 2;
        }
        bars = bar ? position / bar : 0;
        clock->pulse = 6;
        clock->sum = 0;
        clock->beats = (uint16_t)position;
        clock->beat = (uint16_t)(position - bar * bars);
        clock->sixteenth = sixteenth;
        lumi_clock_pulse(clock, events);
        return 1;
    case 0xF8:
        lumi_clock_pulse(clock, events);
        return 1;
    case 0xFA:
        clock->external = 1;
        clock->ticks = 0;
        clock->sum = 0;
        clock->stopped = 0;
        clock->beats = 0;
        clock->beat = 0;
        clock->sixteenth = 0;
        clock->pulse = -1;
        return 1;
    case 0xFB:
        clock->external = 1;
        clock->stopped = 0;
        clock->pulse = -1;
        return 1;
    case 0xFC:
        clock->stopped = 1;
        clock->external = 0;
        return 1;
    default:
        return 0;
    }
}
