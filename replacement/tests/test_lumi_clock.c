#include "lumi_clock.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    uint32_t id, a;
} event;

static event events[64];
static unsigned int count;

static void push(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    (void)context;
    assert(b == 0 && c == 0 && count < 64);
    events[count].id = id;
    events[count].a = a;
    ++count;
}

static const lumi_event_queue queue = {NULL, push};

static void test_boot(void)
{
    lumi_clock clock;

    lumi_clock_init(&clock);
    assert(!clock.external && clock.tempo8 == 960 && clock.beats_per_bar == 4 && clock.period == 208);
    assert(clock.pulse == 0 && clock.sixteenth == 0 && clock.beats == 0 && clock.beat == 0);
    assert(clock.ticks == 0 && clock.sum == 0 && !clock.stopped);
}

static void test_pulses(void)
{
    lumi_clock clock;
    unsigned int i;

    lumi_clock_init(&clock);
    count = 0;
    for (i = 0; i < 5; ++i)
        lumi_clock_pulse(&clock, &queue);
    assert(count == 0 && clock.pulse == 5);
    lumi_clock_pulse(&clock, &queue);
    assert(count == 1 && events[0].id == LUMI_CLOCK_EVENT_SIXTEENTH && events[0].a == 0 && clock.pulse == 0);
    for (i = 6; i < 96; ++i)
        lumi_clock_pulse(&clock, &queue);
    /* Per beat four 16ths and the beat; the bar after the fourth. */
    assert(count == 21);
    for (i = 0; i < 4; ++i) {
        assert(events[5 * i].id == LUMI_CLOCK_EVENT_SIXTEENTH && events[5 * i].a == 4 * i);
        assert(events[5 * i + 3].a == 4 * i + 3);
        assert(events[5 * i + 4].id == LUMI_CLOCK_EVENT_BEAT && events[5 * i + 4].a == i);
    }
    assert(events[20].id == LUMI_CLOCK_EVENT_BAR && events[20].a == 1);
    assert(clock.beats == 4 && clock.beat == 0 && clock.period == 208);
}

static void test_internal(void)
{
    lumi_config_table table;
    lumi_clock clock;
    unsigned int i;

    lumi_config_table_reset(&table);
    lumi_config_table_set(&table, 26, 100);
    assert(lumi_config_table_value(&table, 26) == 100);
    lumi_clock_init(&clock);
    lumi_clock_tempo(&clock, &table);
    assert(clock.tempo8 == 800 && clock.period == 250);
    count = 0;
    for (i = 0; i < 249; ++i)
        lumi_clock_tick(&clock);
    lumi_clock_ms(&clock, &queue);
    assert(clock.pulse == 0 && clock.ticks == 249);
    lumi_clock_tick(&clock);
    lumi_clock_ms(&clock, &queue);
    assert(clock.pulse == 1 && clock.ticks == 0 && clock.sum == 250 && count == 0);
    /* The internal sum is never cleared. */
    for (i = 0; i < 23 * 250; ++i) {
        lumi_clock_tick(&clock);
        lumi_clock_ms(&clock, &queue);
    }
    assert(count == 5 && events[4].id == LUMI_CLOCK_EVENT_BEAT && clock.sum == 24 * 250 && clock.period == 250);
}

static void test_external(void)
{
    lumi_config_table table;
    lumi_clock clock;
    unsigned int i, j;

    lumi_config_table_reset(&table);
    lumi_clock_init(&clock);
    count = 0;
    assert(lumi_clock_message(&clock, 0xFA, 0, 0, &queue));
    assert(clock.external && clock.pulse == -1 && clock.ticks == 0 && clock.beats == 0);
    /* 25 pulses of 208 ticks: the start's extra pulse counts into the first beat. */
    for (i = 0; i < 25; ++i) {
        for (j = 0; j < 208; ++j)
            lumi_clock_tick(&clock);
        lumi_clock_ms(&clock, &queue); /* no internal pulse */
        assert(lumi_clock_message(&clock, 0xF8, 0, 0, &queue));
    }
    assert(count == 5 && events[4].id == LUMI_CLOCK_EVENT_BEAT && events[4].a == 0);
    assert(clock.period == 54 && clock.tempo8 == 923 && clock.sum == 0);
    lumi_clock_tempo(&clock, &table);
    assert(lumi_config_table_value(&table, 26) == 115);
    assert(lumi_clock_message(&clock, 0xFC, 0, 0, &queue));
    assert(!clock.external && clock.stopped && clock.period == 54); /* until the next tempo update */
    assert(lumi_clock_message(&clock, 0xFB, 0, 0, &queue));
    assert(clock.external && !clock.stopped && clock.pulse == -1 && clock.beats == 1);
    assert(!lumi_clock_message(&clock, 0xF9, 0, 0, &queue));
    assert(!lumi_clock_message(&clock, 0x90, 60, 100, &queue));
}

static void test_song_position(void)
{
    lumi_clock clock;

    lumi_clock_init(&clock);
    count = 0;
    /* Position 10 counts as quarter notes: beat 2 of bar 2, at its last 16th. */
    assert(lumi_clock_message(&clock, 0xF2, 10, 0, &queue));
    assert(count == 2 && events[0].id == LUMI_CLOCK_EVENT_SIXTEENTH && events[0].a == 11);
    assert(events[1].id == LUMI_CLOCK_EVENT_BEAT && events[1].a == 2);
    assert(clock.beats == 11 && clock.beat == 3 && clock.sixteenth == 0 && clock.pulse == 0);
    count = 0;
    assert(lumi_clock_message(&clock, 0xF2, 0x7F, 0x01, &queue)); /* 255 */
    assert(count == 3 && events[0].a == 15 && events[1].a == 3);
    assert(events[2].id == LUMI_CLOCK_EVENT_BAR && events[2].a == 64);
    assert(clock.beats == 256 && clock.beat == 0);
}

int main(void)
{
    test_boot();
    test_pulses();
    test_internal();
    test_external();
    test_song_position();
    puts("lumi_clock tests passed");
    return 0;
}
