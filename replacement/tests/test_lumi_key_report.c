#include "lumi_keys.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* Independent reader for the wire's seven-bit bytes. */
static uint32_t field(const lumi_packet_large *packet, unsigned int *at, unsigned int bits)
{
    uint32_t value = 0;
    unsigned int i;

    for (i = 0; i < bits; ++i, ++*at)
        value |= (uint32_t)((packet->data[*at / 7] >> (*at % 7)) & 1u) << i;
    return value;
}

static void test_encoder(void)
{
    lumi_packet_large packet, saved;
    unsigned int at = 0;

    memset(&packet, 0xA5, sizeof(packet));
    packet.index = packet.bit = 0;
    assert(lumi_packet_large_touch(&packet, 19, 0, 23, 4009, 127, 80));
    assert(packet.index == 10 && packet.bit == 3);
    assert(field(&packet, &at, 7) == 19);
    assert(field(&packet, &at, 5) == 0);
    assert(field(&packet, &at, 5) == 23);
    assert(field(&packet, &at, 12) == 4009);
    assert(field(&packet, &at, 12) == 2048);
    assert(field(&packet, &at, 8) == 127);
    assert(field(&packet, &at, 8) == 0);
    assert(field(&packet, &at, 8) == 0);
    assert(field(&packet, &at, 8) == 80);
    assert(packet.data[11] == 0xA5); /* untouched tail */
    packet.index = 243;
    packet.bit = 5; /* 245*7 + 5 + 73 = 1793, one too many */
    saved = packet;
    assert(!lumi_packet_large_touch(&packet, 21, 0, 0, 85, 127, 1));
    assert(memcmp(&packet, &saved, sizeof(packet)) == 0);
    packet.bit = 4;
    assert(lumi_packet_large_touch(&packet, 21, 0, 0, 85, 127, 1));
    packet.index = 247;
    packet.bit = 1; /* 249*7 + 1 + 49 = 1793 */
    saved = packet;
    assert(!lumi_packet_large_pressure(&packet, 0, 85, 254));
    assert(memcmp(&packet, &saved, sizeof(packet)) == 0);
    packet.bit = 0;
    assert(lumi_packet_large_pressure(&packet, 0, 85, 254));
}

static void init(lumi_keys *engine)
{
    lumi_keys_config config;
    const float references[3] = {0};

    lumi_keys_config_defaults(&config);
    config.fixed_velocity = 1;
    config.fixed_velocity_value = 80;
    assert(lumi_keys_init(engine, &config, references) == LUMI_KEYS_OK);
}

static void test_key_sites(void)
{
    lumi_keys engine;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {0};
    lumi_packet_large packet;
    uint16_t frames = 47;
    uint8_t send = 0, api = 1, suppress = 0;
    lumi_keys_report report = {&packet, &frames, &send, &api, &suppress};
    unsigned int i;

    init(&engine);
    pairs[0].side[0] = pairs[0].side[1] = 1800;
    memset(&packet, 0xA5, sizeof(packet));
    packet.index = 255; /* no room, but stock still sends and resets frames */
    packet.bit = 0;
    for (i = 0; i < 6; ++i)
        assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 1 && frames == 0 && packet.index == 255);
    send = 0;
    frames = 48;
    assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 1 && frames == 48); /* pressure, even without room */
    send = 0;
    suppress = 2;
    assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 0);
    suppress = 0;
    frames = 0xFFFF; /* signed counter: no pressure */
    assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 0);
    frames = 48;
    engine.config.aftertouch_mode = 4;
    assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 0);
    /* Lift is not disabled by aftertouch mode 4 and does not reset frames. */
    pairs[0].side[0] = pairs[0].side[1] = 0;
    for (i = 0; i < 50; ++i)
        assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &report) == LUMI_KEYS_OK);
    assert(send == 1 && frames == 48);
}

static void test_invalid(void)
{
    lumi_keys engine, saved;
    lumi_keys_result result;
    lumi_sensor_pair pairs[24] = {0};
    lumi_packet_large packet, packet_before;
    uint16_t frames = 0;
    uint8_t byte = 0;
    lumi_keys_report report = {&packet, &frames, &byte, &byte, &byte};
    unsigned int i;

    init(&engine);
    memset(&packet, 0, sizeof(packet));
    saved = engine;
    packet_before = packet;
    for (i = 0; i < 5; ++i) {
        lumi_keys_report bad = report;
        switch (i) {
        case 0: bad.packet = NULL; break;
        case 1: bad.frames = NULL; break;
        case 2: bad.send = NULL; break;
        case 3: bad.api = NULL; break;
        default: bad.suppress = NULL; break;
        }
        assert(lumi_keys_step_pairs_report(&engine, pairs, 0, &result, &bad) == LUMI_KEYS_INVALID);
        assert(memcmp(&engine, &saved, sizeof(engine)) == 0);
        assert(memcmp(&packet, &packet_before, sizeof(packet)) == 0);
        assert(frames == 0 && byte == 0);
    }
}

typedef struct {
    const lumi_keys *engine;
    const lumi_keys_report *report;
    lumi_keys_result events;
} capture;

static void receive(void *context, const lumi_keys_event *event)
{
    capture *c = context;
    const lumi_key_state *key = &c->engine->key[event->key];

    assert(*c->report->send == 1);
    if (event->kind == LUMI_KEYS_NOTE_ON || event->kind == LUMI_KEYS_KEY_STRIKE) {
        assert(key->state == LUMI_KEYS_ATTACK); /* not a deferred frame replay */
        assert(*c->report->frames == 0);
        assert(event->mapped_velocity == 80.0f);
        assert(event->slope > 0.0f);
    } else if (event->kind == LUMI_KEYS_NOTE_OFF || event->kind == LUMI_KEYS_KEY_LIFT) {
        assert(key->state == LUMI_KEYS_RELEASE_PENDING);
        assert(event->mapped_velocity == 80.0f);
    }
    c->events.event[c->events.count++] = *event;
}

static void test_live_prefix_and_diagnostics(void)
{
    lumi_keys live, transactional, saved;
    lumi_keys_result result, sentinel;
    lumi_sensor_pair pairs[24] = {0};
    lumi_packet_large packet = {0};
    uint16_t frames = 47;
    uint8_t send = 0, api = 1, suppress = 0;
    lumi_keys_report report = {&packet, &frames, &send, &api, &suppress};
    capture c = {&live, &report, {0}};
    lumi_keys_sink sink = {&c, receive};
    unsigned int handler, i;

    for (handler = 0; handler < 2; ++handler) {
        init(&live);
        live.config.board_variant = 11; /* no variant-7 edge-key holdoff bypass */
        live.config.key_handler = (uint8_t)handler;
        live.config.glide = 0;
        live.config.pressure = 0;
        transactional = live;
        pairs[0].side[0] = pairs[0].side[1] = 1800.0f;
        frames = 47;
        c.events.count = 0;
        for (i = 0; i < 6; ++i) {
            assert(lumi_keys_run_pairs(&live, pairs, &report, &sink) == LUMI_KEYS_OK);
            assert(lumi_keys_step_pairs(&transactional, pairs, 0, &result) == LUMI_KEYS_OK);
        }
        assert(c.events.count == 1 && result.count == 1);
        assert(memcmp(&c.events.event[0], &result.event[0], sizeof result.event[0]) == 0);
        assert(live.sounding_count == (handler == 0));
        pairs[0].side[0] = pairs[0].side[1] = 0;
        for (i = 0; i < 50; ++i)
            assert(lumi_keys_run_pairs(&live, pairs, &report, &sink) == LUMI_KEYS_OK);
        assert(c.events.count == 2 && live.key[0].state == LUMI_KEYS_IDLE);
    }

    init(&live);
    live.config.glide = live.config.pressure = 0;
    pairs[0].side[0] = pairs[0].side[1] = 1800.0f;
    for (i = 0; i < 5; ++i)
        assert(lumi_keys_run_pairs(&live, pairs, &report, &sink) == LUMI_KEYS_OK);
    live.key[1].pressure_signal = NAN; /* failure after key 0's strike */
    saved = transactional = live;
    memset(&sentinel, 0xA5, sizeof sentinel);
    result = sentinel;
    c.events.count = 0;
    frames = 47;
    assert(lumi_keys_run_pairs(&live, pairs, &report, &sink) == LUMI_KEYS_NUMERIC);
    assert(c.events.count == 1 && live.key[0].state == LUMI_KEYS_HELD && live.sounding_count == 1);
    assert(live.frame == saved.frame && frames == 0 && send == 1);
    assert(lumi_keys_step_pairs(&transactional, pairs, 0, &result) == LUMI_KEYS_NUMERIC);
    assert(memcmp(&saved, &transactional, sizeof saved) == 0);
    assert(memcmp(&result, &sentinel, sizeof result) == 0);
    sink.emit = NULL;
    assert(lumi_keys_run_pairs(&live, pairs, &report, &sink) == LUMI_KEYS_INVALID);
}

int main(void)
{
    test_encoder();
    test_key_sites();
    test_invalid();
    test_live_prefix_and_diagnostics();
    puts("lumi_key_report: encoder, live event state/diagnostics, numeric prefix and API checks pass");
    return 0;
}
