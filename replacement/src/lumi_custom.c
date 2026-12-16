/* c2.2.0 (LUMI_FIX_NATIVE, docs/fixes/v2-6.md): the owner's custom program,
 * replacement/littlefoot/CustomRoliPianoM.littlefoot (v2-5), in C where the VM ran it. Each
 * function is the program's of the same name, statement for statement, with the VM's integer
 * operations (32-bit wrap, ARM's shifts and division), its float operations (lumi_f32.h), its
 * non-short-circuit && and || (both sides evaluated, left to right) and private copies of the
 * natives it calls, which behave as lumi_vm_natives.c's. A division by zero ends the handler,
 * as the VM's error 6 did (lumi_custom.fault); its callers return at once.
 *
 * Two switches change what the program does, each off for the differential against the VM
 * (scripts/native_diff.py):
 *   LUMI_NATIVE_FRAME_RATE   the keys' press and move every frame, not every 20th; the
 *                            expression's smoothing at that rate, and its sends paced by value
 *                            and time (frame_send()).
 *   LUMI_NATIVE_SCRIPT_FIXES the program's quirks fixed (SCRIPT_FIX below), each named.
 */
#include "lumi_fix.h"

#if LUMI_FIX_NATIVE

#include "lumi_vm_core.h"

#include <stddef.h>

#include "lumi_argb.h"
#include "lumi_f32.h"
#include "lumi_packet.h"

#define SCRIPT_FIX LUMI_NATIVE_SCRIPT_FIXES

/* Topology image offsets of the cluster natives (lumi_vm_natives.c). */
#define CLUSTER_WIDTH 0xD30u
#define CLUSTER_X 0xD38u
#define CLUSTER_MASTER 0xD40u /* u8 */
#define CLUSTER_BLOCK 0xD48u  /* words */
#define CLUSTER_BLOCKS 64u

/* The program's arrays, in its declaration order: 24 words each on its heap. */
enum { CHANNEL, AT_CURRENT, AT_GOAL, BEND_CURRENT, BEND_GOAL, LOOP_TIMES, LANES, VELOCITIES, NOTES };

/* Config items. */
enum {
    MIDI_USE_MPE = 2,
    BEND_RANGE = 3,
    OCTAVE = 4,
    TOPOLOGY_OCTAVE = 8,
    VELOCITY_SENSITIVITY = 10,
    GLIDE_SENSITIVITY = 11,
    PRESSURE_SENSITIVITY = 13,
    LIFT_SENSITIVITY = 14,
    MODE = 20,
    SCALE = 22,
    CHORD = 24,
    Z_TRACKING = 32,
    BRIGHTNESS = 36,
    MPE_ZONE = 40,
    MIN_VELOCITY = 64,
    MAX_VELOCITY = 65,
    MIN_PRESSURE = 66,
    MAX_PRESSURE = 67,
    THROTTLE_PRESSURE = 68,
    MIN_BEND = 69,
    MAX_BEND = 70,
    THROTTLE_BEND = 71,
    MODE0_POLY = 72,
    VELOCITY_MARK = 76
};

#define KEYS LUMI_CUSTOM_KEYS
#define CENTRE256 (8192 << 8)

/* The VM's integer operations: two's complement words. */

static inline int32_t add(int32_t a, int32_t b)
{
    return lumi_vm_signed((uint32_t)a + (uint32_t)b);
}

static inline int32_t sub(int32_t a, int32_t b)
{
    return lumi_vm_signed((uint32_t)a - (uint32_t)b);
}

static inline int32_t mul(int32_t a, int32_t b)
{
    return lumi_vm_signed((uint32_t)a * (uint32_t)b);
}

static inline int32_t shl(int32_t a, int32_t n)
{
    return lumi_vm_signed(lumi_vm_lsl((uint32_t)a, (uint32_t)n));
}

static inline int32_t asr(int32_t a, int32_t n)
{
    return lumi_vm_signed(lumi_vm_asr((uint32_t)a, (uint32_t)n));
}

/* Division and remainder by a divisor the program never makes 0. */
static inline int32_t quo(int32_t a, int32_t b)
{
    return lumi_vm_signed(lumi_vm_sdiv((uint32_t)a, (uint32_t)b));
}

static inline int32_t rem(int32_t a, int32_t b)
{
    return sub(a, mul(quo(a, b), b));
}

static int ok(const lumi_vm_call *c)
{
    return c->status == LUMI_KEYS_OK;
}

/* The handler has ended: a division by zero, or a call the VM would have stopped at. */
static int ended(const lumi_vm_call *c)
{
    return c->vm->custom.fault != 0 || !ok(c);
}

/* The heap's word: array's element index, through the VM's bound on the heap's bytes. */
static int32_t get(lumi_vm_call *c, unsigned int array, int32_t index)
{
    uint32_t byte = 4u * (KEYS * array + (uint32_t)index);

    return byte <= LUMI_CUSTOM_HEAP - 4 ? c->vm->custom.heap[byte / 4] : 0;
}

static void put(lumi_vm_call *c, unsigned int array, int32_t index, int32_t value)
{
    uint32_t byte = 4u * (KEYS * array + (uint32_t)index);

    if (byte <= LUMI_CUSTOM_HEAP - 4)
        c->vm->custom.heap[byte / 4] = value;
}

/* The natives (lumi_vm_natives.c). */

static int32_t clamp_i(int32_t lo, int32_t hi, int32_t v)
{
    return v < lo ? lo : v >= hi ? hi : v;
}

static float clamp_f(float lo, float hi, float v)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int32_t abs_i(int32_t a)
{
    return a < 0 ? sub(0, a) : a;
}

static int32_t max_i(int32_t a, int32_t b)
{
    return a < b ? b : a;
}

static int32_t milliseconds(const lumi_vm_call *c)
{
    return lumi_vm_signed(c->env->tick);
}

static int32_t config(lumi_vm_call *c, int32_t id)
{
    return ok(c) ? lumi_config_table_value(&c->env->config->table, (uint32_t)id & 0xFF) : 0;
}

/* Stock 0x0802BD1C (lumi_config_set). */
static void set_config(lumi_vm_call *c, int32_t id, int32_t value)
{
    lumi_config *settings = c->env->config;
    uint32_t item = (uint32_t)id & 0xFF;
    lumi_config_env env;

    if (!ok(c) || lumi_config_table_value(&settings->table, item) == value)
        return;
    lumi_vm_config_env(c, &env);
    lumi_config_apply(settings, &env, c->env->topology, item, value);
}

/* Stock 0x08028E58 (lumi_config_set_range). */
static void set_range(lumi_vm_call *c, int32_t id, int32_t lo, int32_t hi)
{
    lumi_config *settings = c->env->config;
    lumi_config_table *table = &settings->table;
    uint32_t item = (uint32_t)id & 0xFF;
    int32_t index, min;

    if (!ok(c))
        return;
    min = lumi_config_table_find(table, item, &index) ? table->entries[index].min : 0;
    if (lo == min && lumi_config_table_max(table, item) == hi)
        return;
    lumi_config_table_range(table, item, lo, hi);
    if (c->vm->api == 0 || !lumi_config_table_active(table, item) || settings->sync != 0)
        return;
    settings->sync_index = 0;
    settings->sync = 1;
    settings->sync_due = c->env->tick + 100;
}

static void set_active(lumi_vm_call *c, int32_t id, int32_t active, int32_t save)
{
    if (ok(c))
        lumi_config_table_flags(&c->env->config->table, (uint32_t)id & 0xFF, active != 0, save != 0);
}

/* Stock 0x0802B9B0: a config packet to the block, through the router. */
static void set_remote(lumi_vm_call *c, int32_t block, int32_t id, int32_t value)
{
    const uint8_t *record;
    lumi_packet packet;

    if (!ok(c))
        return;
    record = lumi_topology_find(c->env->topology, (uint32_t)block);
    lumi_packet_begin(&packet, record != NULL ? record[LUMI_TOPOLOGY_INDEX] : 0);
    if (lumi_packet_room(&packet, 0x33)) {
        lumi_packet_bits(&packet, 0x10, 7);
        lumi_packet_bits(&packet, 0, 4);
        lumi_packet_bits(&packet, (uint32_t)id & 0xFF, 8);
        lumi_packet_bits(&packet, (uint32_t)value, 32);
    }
    lumi_packet_finish(&packet);
    lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), packet.data, lumi_packet_length(&packet)));
}

/* The topology image's little-endian field at offset. */
static int32_t topology(lumi_vm_call *c, uint32_t offset, unsigned int size)
{
    uint32_t value = 0;
    unsigned int k;

    if (offset > LUMI_TOPOLOGY_SIZE - size)
        return lumi_vm_unsupported(c); /* past the topology */
    for (k = 0; k < size; ++k)
        value |= (uint32_t)c->topology[offset + k] << 8 * k;
    return lumi_vm_signed(value);
}

static int32_t cluster_width(lumi_vm_call *c)
{
    return topology(c, CLUSTER_WIDTH, 4);
}

static int32_t cluster_x(lumi_vm_call *c)
{
    return topology(c, CLUSTER_X, 4);
}

static int32_t blocks_in_cluster(lumi_vm_call *c)
{
    return topology(c, LUMI_TOPOLOGY_BLOCKS, 4);
}

static int32_t block_in_cluster(lumi_vm_call *c, int32_t i)
{
    uint32_t k = (uint32_t)i & 0xFF;

    /* Fixed (F6): 0 past the cluster's block ids, where stock reads on into the records. */
    if (LUMI_FIX_F6 && k >= CLUSTER_BLOCKS)
        return 0;
    return topology(c, CLUSTER_BLOCK + 4 * k, 4);
}

static int32_t master_in_cluster(lumi_vm_call *c)
{
    return topology(c, CLUSTER_MASTER, 1);
}

static int32_t master_block(lumi_vm_call *c)
{
    return *c->records != 0 ? topology(c, LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_MASTER, 1) : 0;
}

static int32_t block_for_index(lumi_vm_call *c, int32_t i)
{
    uint32_t k = (uint32_t)i & 0xFF;

    if (k >= *c->records)
        return 0;
    return topology(c, LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_RECORD_SIZE * k + LUMI_TOPOLOGY_UID, 4);
}

/* Stock 0x0802703C with the value's decimal digits, sent only while a host is in charge. */
static void log_int(lumi_vm_call *c, int32_t v)
{
    char reversed[10], text[12];
    uint32_t value = v < 0 ? 0u - (uint32_t)v : (uint32_t)v;
    unsigned int n = 0, k = 0;

    if (v < 0)
        text[k++] = '-';
    do {
        reversed[n++] = (char)('0' + value % 10);
        value /= 10;
    } while (value != 0);
    while (n != 0)
        text[k++] = reversed[--n];
    text[k] = '\0';
    if (ok(c) && c->vm->api != 0)
        lumi_vm_log(c, text);
}

static int32_t make_argb(int32_t a, int32_t r, int32_t g, int32_t b)
{
    const uint32_t v[4] = {(uint32_t)a, (uint32_t)r, (uint32_t)g, (uint32_t)b};
    uint32_t colour = 0;
    unsigned int i;

    for (i = 0; i < 4; ++i)
        colour = colour << 8 | (v[i] > 255 ? 255 : v[i]);
    return lumi_vm_signed(colour);
}

/* Stock 0x080234A0. */
static int32_t blend(int32_t base, int32_t overlay)
{
    if ((uint32_t)base >> 24 == 0)
        return overlay;
    return lumi_vm_signed(lumi_argb_blend((uint32_t)base, (uint32_t)overlay));
}

static void display_word(lumi_vm_call *c, uint32_t pixel, uint32_t colour)
{
    uint8_t *at = &c->vm->image[VM_DISPLAY - LUMI_VM_OBJECT + 4 * pixel];

    at[0] = (uint8_t)colour;
    at[1] = (uint8_t)(colour >> 8);
    at[2] = (uint8_t)(colour >> 16);
    at[3] = (uint8_t)(colour >> 24);
}

static void fill_pixel(lumi_vm_call *c, int32_t colour, int32_t x, int32_t y)
{
    if ((uint32_t)x > 23 || (uint32_t)y > 1 || !ok(c))
        return;
    display_word(c, (uint32_t)x + 24 * (uint32_t)y, (uint32_t)colour | 0xFF000000u);
}

static void clear_display(lumi_vm_call *c)
{
    uint32_t i;

    if (!ok(c))
        return;
    for (i = 0; i < LUMI_VM_PIXELS; ++i)
        display_word(c, i, 0xFF000000u);
}

static void send_note(lumi_vm_call *c, uint8_t status, int32_t channel, int32_t note, int32_t velocity)
{
    if (ok(c))
        lumi_vm_note(c, status, (uint8_t)channel, (uint8_t)note & 0x7F, (uint8_t)velocity & 0x7F);
}

static void send_aftertouch(lumi_vm_call *c, int32_t channel, int32_t note, int32_t value)
{
    if (ok(c))
        lumi_vm_result(c, lumi_midi_out_poly_pressure(c->env->out, lumi_vm_route(c), (uint8_t)channel,
                                                      (uint8_t)note, (uint8_t)value));
}

/* Stock 0x0802ADD2. */
static void send_channel_pressure(lumi_vm_call *c, int32_t channel, int32_t value)
{
    if (ok(c))
        lumi_vm_result(c, lumi_midi_out_send_two(c->env->out, lumi_vm_route(c), 0xD0 | ((uint32_t)channel & 0x0F),
                                                 (uint8_t)(value & 0x7F)));
}

/* Stock 0x0802AD8C through the channel's bend record. */
static void send_pitch_bend(lumi_vm_call *c, int32_t channel, int32_t bend)
{
    uint32_t ch = (uint32_t)channel & 0xFF, value = (uint32_t)bend & 0xFFFF;
    lumi_midi_out_bend *record;

    if (!ok(c))
        return;
    if (ch > 15) { /* fixed (F26): no record past channel 15's; stock's reached unmodelled bytes */
        if (!LUMI_FIX_F26)
            lumi_vm_unsupported(c);
        return;
    }
    record = &c->env->out->bend[ch];
    if (record->counter > 31) {
        record->target = (uint16_t)value;
        return;
    }
    record->current = (uint16_t)value;
    lumi_vm_result(c, lumi_midi_out_send(c->env->out, lumi_vm_route(c), (uint8_t)(0xE0 | ch), (uint8_t)(value & 0x7F),
                                         (uint8_t)(value >> 7 & 0x7F)));
}

/* Stock 0x0802A026 (lumi_vm_natives.c's assign_channel without its pacing). */
static int32_t assign_channel(lumi_vm_call *c, int32_t note_word)
{
    lumi_config_table *table = &c->env->config->table;
    lumi_keys_channels *channels = &c->env->keys->channels;
    uint32_t note = (uint32_t)note_word & 0xFF, mode, zone, lo, hi, k, count, ch, range;
    uint32_t vacant = 0, same = 0xFF, after = 0xFF, first = 0xFF, best;
    int32_t distance;
    uint8_t score[16];

    if (!ok(c))
        return 0;
    mode = (uint8_t)lumi_config_table_value(table, 2);
    channels->mode = (uint8_t)mode;
    zone = (uint8_t)lumi_config_table_value(table, 40);
    channels->zone = (uint8_t)zone;
    if (mode == 1) {
        if (zone == 0) {
            channels->lo = 1;
            channels->hi = (uint8_t)lumi_config_table_value(table, 9);
        } else if (zone == 1) {
            channels->hi = 14;
            channels->lo = (uint8_t)(15 - (uint32_t)lumi_config_table_value(table, 9));
        }
    } else if (mode == 0) {
        channels->lo = (uint8_t)((uint32_t)lumi_config_table_value(table, 0) - 1);
        channels->hi = (uint8_t)((uint32_t)lumi_config_table_value(table, 1) - 1);
    } else if (mode == 2) {
        ch = (uint8_t)((uint32_t)lumi_config_table_value(table, 0) - 1);
        channels->lo = (uint8_t)ch;
        channels->hi = (uint8_t)ch;
        goto found;
    }
    lo = channels->lo;
    hi = channels->hi;
    /* Fixed (F28): the range's channels up to 15, the 16 the scores have room for. */
    if (LUMI_FIX_F28 && hi > 15)
        hi = 15;
    for (k = lo; k <= hi; ++k) {
        if (k > 15) /* stock's scores past its buffer */
            return lumi_vm_unsupported(c);
        count = channels->count[k];
        if (count == 0) {
            if (channels->released[k] == note)
                same = k;
            ++vacant;
            if (first == 0xFF)
                first = k;
            if (channels->last < k && after > 15)
                after = k;
        }
        score[k] = (uint8_t)count;
    }
    if (vacant != 0) {
        ch = same <= 15 ? same : after <= 15 ? after : first;
    } else {
        range = lo <= hi ? (0xFFFFu << lo & 0xFFFFu >> (15 - hi)) : 0; /* hi is at most 15 */
        for (k = 0; k < 16; ++k) {
            if ((range >> k & 1) == 0)
                continue;
            distance = lumi_vm_s8(note - channels->released[k]);
            if (distance < 0)
                distance = lumi_vm_s8(channels->released[k] - note);
            if (distance == 0)
                score[k] = (uint8_t)(score[k] + 5);
            else if (distance <= 4)
                --score[k]; /* every count in the range is not 0 */
        }
        best = 0xFF;
        ch = lo;
        for (k = lo; k <= hi; ++k)
            if (score[k] < best) {
                ch = k;
                best = score[k];
            }
    }
found:
    /* Fixed (F28): a channel past 15, of a range that holds none, is not recorded. */
    if (!LUMI_FIX_F28 || ch <= 15)
        channels->last = (uint8_t)ch;
    if (ch <= 15)
        ++channels->count[ch];
    else if (!LUMI_FIX_F28)
        return lumi_vm_unsupported(c); /* stock's count past the counts */
    return (int32_t)(ch & 0x0F);
}

/* Stock 0x0802A198, then 0x08028150: the channel's bend, pressure and slide forgotten, and
 * every poly pressure. */
static void deassign_channel(lumi_vm_call *c, int32_t note, int32_t channel_word)
{
    lumi_keys_channels *channels = &c->env->keys->channels;
    lumi_midi_out *out = c->env->out;
    uint32_t channel = (uint32_t)channel_word & 0xFF, count, i;

    if (!ok(c))
        return;
    if (channel <= 15) {
        count = channels->count[channel];
        channels->released[channel] = (uint8_t)note;
        if (count != 0)
            channels->count[channel] = (uint8_t)(count - 1);
        out->last_bend[channel] = 0xFFFF;
        out->last_pressure[channel] = 0xFF;
        out->last_slide[channel] = 0xFF;
    } else if (!LUMI_FIX_F6) { /* fixed (F6): no fields past channel 15's */
        lumi_vm_unsupported(c);
        return;
    }
    for (i = 0; i < LUMI_MIDI_OUT_POLY_SLOTS; ++i)
        out->poly[i][0] = out->poly[i][1] = out->poly[i][2] = 0xFF;
}

static void set_use_default_key_handler(lumi_vm_call *c)
{
    if (!ok(c))
        return;
    c->env->keys->config.key_handler = LUMI_KEYS_HANDLER_LITTLEFOOT;
    c->vm->scale_leds = 0;
}

#if LUMI_NATIVE_FRAME_RATE
/* The expression at frame rate: a stream (a channel's bend or pressure, a key's poly
 * pressure) sends a value it has not sent last, no sooner after its last send than 8 ms and
 * 3 ms a held key, up to 20 ms: what the program's loop sent (a step every 20 frames, about
 * 50 a second; the script's comment says 20 Hz), and the MIDI's bandwidth,
 * shared by the keys held. A strike's sends are the program's, without the pacing. */
typedef lumi_custom_sent sent_record;

static uint32_t held_keys(const lumi_custom *g)
{
    uint32_t x = (uint32_t)g->key_on_forward & 0xFFFFFFu;

    x -= x >> 1 & 0x55555555u;
    x = (x & 0x33333333u) + (x >> 2 & 0x33333333u);
    x = (x + (x >> 4)) & 0x0F0F0F0Fu;
    return (x * 0x01010101u) >> 24;
}

static int due(const lumi_vm_call *c, const sent_record *s, int32_t value)
{
    uint32_t wait = 3 * held_keys(&c->vm->custom) + 8;

    if (s->value == value)
        return 0;
    return s->value == -1 || c->env->tick - s->tick >= (wait < 20 ? wait : 20);
}

static void sent(const lumi_vm_call *c, sent_record *s, int32_t value)
{
    s->value = value;
    s->tick = c->env->tick;
}

static sent_record *bend_stream(lumi_vm_call *c, int32_t channel)
{
    return &c->vm->custom.sent_bend[(uint32_t)channel & 0x0F];
}

static sent_record *pressure_stream(lumi_vm_call *c, int32_t channel)
{
    return &c->vm->custom.sent_pressure[(uint32_t)channel & 0x0F];
}

static sent_record *poly_stream(lumi_vm_call *c, int32_t key)
{
    return (uint32_t)key < KEYS ? &c->vm->custom.sent_poly[key] : NULL;
}

/* The program's send, noted on its stream. */
static void bend_now(lumi_vm_call *c, int32_t channel, int32_t value)
{
    send_pitch_bend(c, channel, value);
    sent(c, bend_stream(c, channel), value);
}

static void pressure_now(lumi_vm_call *c, int32_t channel, int32_t value)
{
    send_channel_pressure(c, channel, value);
    sent(c, pressure_stream(c, channel), value);
}

static void poly_now(lumi_vm_call *c, int32_t key, int32_t channel, int32_t note, int32_t value)
{
    sent_record *s = poly_stream(c, key);

    send_aftertouch(c, channel, note, value);
    if (s != NULL)
        sent(c, s, value);
}

/* The send at frame rate, when its stream is due. */
static void bend_paced(lumi_vm_call *c, int32_t channel, int32_t value)
{
    if (due(c, bend_stream(c, channel), value))
        bend_now(c, channel, value);
}

static void pressure_paced(lumi_vm_call *c, int32_t channel, int32_t value)
{
    if (due(c, pressure_stream(c, channel), value))
        pressure_now(c, channel, value);
}

static void poly_paced(lumi_vm_call *c, int32_t key, int32_t channel, int32_t note, int32_t value)
{
    sent_record *s = poly_stream(c, key);

    if (s == NULL || due(c, s, value))
        poly_now(c, key, channel, note, value);
}
#else
#define bend_now(c, channel, value) send_pitch_bend(c, channel, value)
#define pressure_now(c, channel, value) send_channel_pressure(c, channel, value)
#define poly_now(c, key, channel, note, value) send_aftertouch(c, channel, note, value)
#endif

/* The program. */

static void on_after_config(lumi_vm_call *c);
static void update_octave_range(lumi_vm_call *c);
static void render_config_page(lumi_vm_call *c, int32_t strike);
static void config_button_down(lumi_vm_call *c, int32_t index);
static void initiate_config_arming(lumi_vm_call *c);
static void render_octave_buttons(lumi_vm_call *c, int32_t counter);
static void config_repaint(lumi_vm_call *c);
static void detect_stuck_notes(lumi_vm_call *c);
static void key_lift(lumi_vm_call *c, int32_t index, int32_t z, int32_t vz);
static void note_event_loop(lumi_vm_call *c, int32_t key, int32_t note, int32_t chan, int strike);
static int32_t get_note(lumi_vm_call *c, int32_t key);

static int32_t mode_mpe(lumi_vm_call *c, int32_t mode)
{
    return config(c, add(101, mul(7, mode)));
}

static int32_t mode_pitch(lumi_vm_call *c, int32_t mode)
{
    return config(c, add(102, mul(7, mode)));
}

static int32_t mode_pressure(lumi_vm_call *c, int32_t mode)
{
    return config(c, add(103, mul(7, mode)));
}

static int32_t mode_poly(lumi_vm_call *c, int32_t mode)
{
    return config(c, add(MODE0_POLY, mode)); /* 0 unset, 1 poly, 2 channel pressure */
}

/* checkAndModifyMPEChoiceForMode */
static void check_mode(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t mpe;

    g->current_octave = config(c, OCTAVE);
    g->current_mode = config(c, MODE);
    g->mode_poly = mode_poly(c, g->current_mode) == 1;
    g->mode_pitch = mode_pitch(c, g->current_mode);
    g->mode_pressure = mode_pressure(c, g->current_mode);
    mpe = mode_mpe(c, g->current_mode) == 1;
    g->mode_mpe = mpe != 0 && g->mode_pitch != 0;
    set_config(c, MIDI_USE_MPE, g->mode_mpe ? 0 : 2);
    on_after_config(c);
}

/* setPitchBendingKeyBitwise */
static void set_pitch_bending_key(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t i;

    g->pitch_bending_key = g->key_on_backward & sub(0, g->key_on_backward);
    if (g->pitch_bending_key == 0)
        for (i = 0; i < 24; ++i) {
            put(c, BEND_CURRENT, i, CENTRE256);
            put(c, BEND_GOAL, i, 8192);
        }
}

/* keyIsPitchBender */
static int32_t is_pitch_bender(lumi_vm_call *c, int32_t key)
{
    lumi_custom *g = &c->vm->custom;
    int32_t ret = (shl(1, sub(24, key)) & g->pitch_bending_key) != 0;

    if (ret)
        g->last_pitch_bender = key;
    return ret;
}

/* configSyncCluster */
static void sync_cluster(lumi_vm_call *c)
{
    int32_t i, j, block;

    if (blocks_in_cluster(c) < 2)
        return;
    for (i = 0; i < blocks_in_cluster(c); ++i) {
        block = block_in_cluster(c, i);
        if (block != block_for_index(c, cluster_x(c)))
            for (j = 0; j < 128; ++j)
                if (j != TOPOLOGY_OCTAVE)
                    set_remote(c, block, j, config(c, j));
    }
}

/* sendConfigItemToCluster */
static void send_to_cluster(lumi_vm_call *c, int32_t id)
{
    int32_t i;

    if (cluster_width(c) < 2)
        return;
    for (i = 0; i < blocks_in_cluster(c); ++i)
        set_remote(c, block_in_cluster(c, i), id, config(c, id));
}

/* updateTopologyShift */
static void update_topology_shift(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t top, x_zero, master_in, master, leads;

    if (cluster_width(c) > 1) {
        top = mul(sub(cluster_x(c), quo(sub(cluster_width(c), 1), 2)), 2);
        if (config(c, TOPOLOGY_OCTAVE) != top) {
            set_config(c, TOPOLOGY_OCTAVE, top);
            log_int(c, TOPOLOGY_OCTAVE);
        }
        x_zero = cluster_x(c) == 0;
        master_in = master_in_cluster(c);
        master = master_block(c);
        leads = (x_zero && master_in == 0) || (master_in != 0 && master != 0);
        if (leads && (g->cluster_width_last != cluster_width(c) || g->x_pos != cluster_x(c))) {
            g->cluster_width_last = cluster_width(c);
            sync_cluster(c);
        }
        g->x_pos = cluster_x(c);
    } else if (config(c, TOPOLOGY_OCTAVE) != 0) {
        set_config(c, TOPOLOGY_OCTAVE, 0);
        log_int(c, TOPOLOGY_OCTAVE);
    }
    g->cluster_width_last = cluster_width(c);
    update_octave_range(c);
}

/* updateOctaveRange */
static void update_octave_range(lumi_vm_call *c)
{
    set_range(c, OCTAVE, -4, 5);
}

static int32_t triangle(int32_t phase)
{
    return mul(8, sub(abs_i(sub(rem(phase, 256), 128)), 64));
}

static void initialise(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t i, j;

    set_active(c, MPE_ZONE, 1, 1);
    /* The sensitivities inactive, yet stored; item 8 (the topology octave) inactive too. */
    for (i = 0; i < 20; ++i)
        set_active(c, i, i < 10 && i != 6 && i != 7 && i != TOPOLOGY_OCTAVE, 1);
    for (i = 20; i < 37; ++i)
        set_active(c, i, i == 20 || i == 36, 1);
    set_range(c, OCTAVE, -4, 5);
    set_range(c, MODE, 0, 3);
    set_range(c, SCALE, 0, 18);
    set_range(c, CHORD, 0, 14);
    set_range(c, Z_TRACKING, 0, 1);
    for (i = 100; i < 107; ++i)
        for (j = 0; j < 4; ++j)
            set_active(c, i + 7 * j, i > 100 && i < 104, 1);
    set_range(c, MIN_VELOCITY, 0, 127);
    set_active(c, MIN_VELOCITY, 1, 1);
    set_range(c, MAX_VELOCITY, 0, 127);
    set_active(c, MAX_VELOCITY, 1, 1);
    set_range(c, MIN_PRESSURE, 0, 127);
    set_active(c, MIN_PRESSURE, 1, 1);
    set_range(c, MAX_PRESSURE, 0, 127);
    set_active(c, MAX_PRESSURE, 1, 1);
    set_range(c, THROTTLE_PRESSURE, 0, 24);
    set_active(c, THROTTLE_PRESSURE, 1, 1);
    set_range(c, MIN_BEND, 0, 8192);
    set_active(c, MIN_BEND, 1, 1);
    set_range(c, MAX_BEND, 0, 8192);
    set_active(c, MAX_BEND, 1, 1);
    set_range(c, THROTTLE_BEND, 0, 24);
    set_active(c, THROTTLE_BEND, 1, 1);
    set_active(c, VELOCITY_MARK, 1, 1);

    /* The defaults of items never set. */
    if (config(c, MIN_VELOCITY) == 0)
        set_config(c, MIN_VELOCITY, 1);
    if (config(c, MAX_VELOCITY) == 0)
        set_config(c, MAX_VELOCITY, 127);
    if (config(c, MIN_PRESSURE) == 0)
        set_config(c, MIN_PRESSURE, 1);
    if (config(c, MAX_PRESSURE) == 0)
        set_config(c, MAX_PRESSURE, 127);
    if (config(c, THROTTLE_PRESSURE) == 0)
        set_config(c, THROTTLE_PRESSURE, 10);
    if (config(c, MAX_BEND) == 0)
        set_config(c, MAX_BEND, 8192);
    if (config(c, THROTTLE_BEND) == 0)
        set_config(c, THROTTLE_BEND, 10);
    for (i = MODE0_POLY; i <= MODE0_POLY + 3; ++i)
        if (config(c, i) == 0)
            set_config(c, i, add(config(c, Z_TRACKING), 1));

    g->min_octave = -4;
    g->max_octave = 5;
    g->cluster_width_last = 1;
    update_topology_shift(c);
    set_use_default_key_handler(c);
    check_mode(c);
    if (ended(c))
        return;
    set_config(c, GLIDE_SENSITIVITY, 127);
    set_config(c, VELOCITY_SENSITIVITY, 48);
    set_config(c, PRESSURE_SENSITIVITY, 127);
    set_config(c, LIFT_SENSITIVITY, 127);
    set_config(c, BEND_RANGE, 16);

    g->key_on_forward = 0;
    g->channel_at_key = -1;
    g->channel_at_value = 0;
    g->last_pitch_bender = -1;
    for (i = 0; i < KEYS; ++i) {
        put(c, LANES, i, 0);
        put(c, VELOCITIES, i, 0);
        put(c, NOTES, i, -1);
        put(c, AT_CURRENT, i, 0);
        put(c, AT_GOAL, i, 0);
        put(c, BEND_CURRENT, i, CENTRE256);
        put(c, BEND_GOAL, i, 8192);
        put(c, LOOP_TIMES, i, -1);
    }
    g->octave_arming = 0;
    g->config_armed = 0;
    sync_cluster(c);
    on_after_config(c);
}

/* orderConfigValues */
static void order_config(lumi_vm_call *c, int32_t lower, int32_t upper, int32_t minval, int32_t maxval)
{
    int32_t lv = config(c, lower), uv = config(c, upper);

    if (lv > uv) {
        set_config(c, upper, lv);
        set_config(c, lower, uv);
        lv = config(c, lower);
        uv = config(c, upper);
    }
    if (lv == uv) {
        uv = add(lv, 1);
        if (uv > maxval) {
            uv = sub(uv, 1);
            lv = sub(lv, 1);
        }
        if (lv < minval) {
            uv = add(uv, 1);
            lv = add(lv, 1);
        }
        set_config(c, upper, uv);
        set_config(c, lower, lv);
    }
}

/* isBlackKey */
static int32_t is_black_key(int32_t key)
{
    int32_t mod = rem(key, 12);

    return rem(mod, 2) == (mod < 5);
}

/* logScale23to1000 and logScale23to10000: start times factor to the power value, clamped.
 * Past hi every further product stays past it, so the loop ends there. */
static float log_scale(int32_t value, float start, float factor, float lo, float hi)
{
    float f = start;
    int32_t i;

    if (value == 0)
        return lo;
    for (i = 0; i < value && !(f > hi); ++i)
        f = lumi_vfp_mul(f, factor);
    return clamp_f(lo, hi, f);
}

/* onAfterLocalConfigChange */
static void on_after_config(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    float pressure, bend;
    int32_t range;

    /* The throttles are 1..24 (0: never set), the scales' 0..23. */
    pressure = log_scale(sub(config(c, THROTTLE_PRESSURE), 1), 8.111f, 1.233f, 0.001f, 1000.0f);
    g->pressure_rate = clamp_i(1, 127 << 8, lumi_vfp_i32(lumi_vfp_div(32512.0f, pressure)));
    bend = log_scale(sub(config(c, THROTTLE_BEND), 1), 16.30f, 1.322f, 0.0001f, 10000.0f);
    g->bend_rate = clamp_i(1, 8192 << 8, lumi_vfp_i32(lumi_vfp_div(2097152.0f, bend)));

    order_config(c, MIN_VELOCITY, MAX_VELOCITY, 0, 127);
    order_config(c, MIN_PRESSURE, MAX_PRESSURE, 0, 127);
    order_config(c, MIN_BEND, MAX_BEND, 0, 8192);

    range = sub(config(c, MAX_PRESSURE), config(c, MIN_PRESSURE));
    if (range == 0) {
        c->vm->custom.fault = 1;
        return;
    }
    g->inverse_pressure = quo(1 << 20, range);
    range = sub(config(c, MAX_BEND), config(c, MIN_BEND));
    if (range == 0) {
        c->vm->custom.fault = 1;
        return;
    }
    g->inverse_bend = quo(1 << 17, range);
    g->event_loop_off = (config(c, THROTTLE_PRESSURE) == 0 && config(c, THROTTLE_BEND) == 0) ||
                        (g->mode_pitch == 0 && g->mode_pressure == 0);
}

/* handleButtonDown */
static void button_down(lumi_vm_call *c, int32_t index)
{
    lumi_custom *g = &c->vm->custom;

    if (g->config_armed) {
        config_button_down(c, index);
        return;
    }
    if (index == 1) {
        g->current_octave = sub(g->current_octave, 1);
        set_config(c, OCTAVE, g->current_octave);
        /* Fixed (script): the octave the config keeps, not one past its range. */
        if (SCRIPT_FIX)
            g->current_octave = config(c, OCTAVE);
        send_to_cluster(c, OCTAVE);
        g->octave_arming |= 1;
    }
    if (index == 2) {
        g->current_octave = add(g->current_octave, 1);
        set_config(c, OCTAVE, g->current_octave);
        if (SCRIPT_FIX)
            g->current_octave = config(c, OCTAVE);
        send_to_cluster(c, OCTAVE);
        g->octave_arming |= 2;
    }
    if (g->octave_arming == 3) {
        g->octave_arming = 0;
        g->config_armed = 1;
        initiate_config_arming(c);
    }
}

/* handleButtonUp */
static void button_up(lumi_vm_call *c, int32_t index)
{
    lumi_custom *g = &c->vm->custom;

    if (index == 0) {
        g->current_mode = add(g->current_mode, 1);
        if (g->current_mode > 3)
            g->current_mode = 0;
        g->repaint_counter = 0; /* the fast blink again */
        set_config(c, MODE, g->current_mode);
        send_to_cluster(c, MODE);
        check_mode(c);
        if (ended(c))
            return;
        if (g->config_armed) {
            render_config_page(c, -1);
            if (ended(c))
                return;
        }
    }
    if (index == 1)
        g->octave_arming = 0;
    if (index == 2)
        g->octave_arming = 0;
}

/* changeAlpha */
static int32_t change_alpha(int32_t colour, int32_t alpha)
{
    return (colour & 0x00FFFFFF) | (shl(alpha, 24) & lumi_vm_signed(0xFF000000u));
}

/* keyLevelsToColor: twelve corner colours weighted by pressure, velocity and the bend's two
 * directions, 5 bits each. */
static int32_t key_levels_to_colour(lumi_vm_call *c, int32_t key)
{
    static const uint32_t corner[12] = {0xBB77BB, 0x96D400, 0xE6FF75, 0x96D400, 0xFF00FF, 0xE6FF75,
                                        0xFFFD00, 0x44FFFF, 0xFFAE00, 0xFFFD00, 0x0066FF, 0xFFAE00};
    int32_t goal = get(c, BEND_GOAL, key);
    uint32_t pb_pos = (uint32_t)clamp_i(0, 31, sub(asr(goal, 8), 32));
    uint32_t pb_neg = (uint32_t)sub(31, clamp_i(0, 31, asr(goal, 8)));
    uint32_t pr = (uint32_t)asr(get(c, AT_GOAL, key), 2), v = (uint32_t)asr(get(c, VELOCITIES, key), 2);
    uint32_t v_inv = 31 - v, pb_pos_inv = 31 - pb_pos, pb_neg_inv = 31 - pb_neg, pr_inv = 31 - pr;
    const uint32_t weight[12] = {
        pr_inv * v_inv * pb_neg_inv * pb_pos_inv, pr_inv * v_inv * pb_neg * pb_pos_inv,
        pr_inv * v_inv * pb_neg_inv * pb_pos,     pr_inv * v * pb_neg * pb_pos_inv,
        pr_inv * v * pb_neg_inv * pb_pos_inv,     pr_inv * v * pb_neg_inv * pb_pos,
        pr * v_inv * pb_neg * pb_pos_inv,         pr * v_inv * pb_neg_inv * pb_pos_inv,
        pr * v_inv * pb_neg_inv * pb_pos,         pr * v * pb_neg * pb_pos_inv,
        pr * v * pb_neg_inv * pb_pos_inv,         pr * v * pb_neg_inv * pb_pos};
    uint32_t ret = 0xFF000000u, sum, mask, shift;
    unsigned int rgb, k;

    for (rgb = 0; rgb < 3; ++rgb) {
        shift = 8 * rgb;
        mask = 0xFFu << shift;
        for (sum = 0, k = 0; k < 12; ++k)
            sum += ((corner[k] & mask) >> shift) * weight[k];
        ret |= lumi_vm_lsl(lumi_vm_asr(sum, 20), shift) & mask; /* (2^5)^4 */
    }
    return lumi_vm_signed(ret);
}

static void repaint(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t i, base, overlay, counter;

    if (!g->config_armed) {
        for (i = 0; i < KEYS; ++i) {
            base = is_black_key(i) ? lumi_vm_signed(0xFF000000u) : lumi_vm_signed(0xFFBBAA99u);
            overlay = get(c, NOTES, i) > -1 ? blend(change_alpha(get(c, LANES, i), 200), key_levels_to_colour(c, i))
                                            : change_alpha(get(c, LANES, i), 235);
            put(c, LANES, i, blend(base, overlay));
            fill_pixel(c, get(c, LANES, i), i, 0);
        }
        if (rem(g->repaint_counter, 20) == 0) {
            check_mode(c);
            if (ended(c))
                return;
        }
        counter = g->repaint_counter;
        g->repaint_counter = add(counter, 1);
        render_octave_buttons(c, counter);
        update_topology_shift(c);
    } else {
        config_repaint(c);
    }
    detect_stuck_notes(c);
}

/* displayOctaveButtons */
static void display_octave_buttons(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;

    fill_pixel(c, g->current_octave > g->min_octave ? g->octave_button_colour : 0, 0, 1);
    fill_pixel(c, g->current_octave < g->max_octave ? g->octave_button_colour : 0, 1, 1);
}

/* renderOctaveButtonsForMode: pressure blue (light: poly), pitch yellow (light: MPE). */
static void render_octave_buttons(lumi_vm_call *c, int32_t counter)
{
    lumi_custom *g = &c->vm->custom;
    int32_t rate = counter < 60 ? 4 : 6;
    int32_t alpha = clamp_i(0, 255, add(127, triangle(asr(mul(rem(counter, shl(1, rate)), 255), rate))));

    if ((g->mode_pitch | g->mode_pressure) == 0)
        g->octave_button_colour = make_argb(255, quo(alpha, 3), alpha, alpha);
    else
        g->octave_button_colour =
            blend(!g->mode_pressure ? lumi_vm_signed(0xFF000000u)
                  : g->mode_poly    ? lumi_vm_signed(0xFF0088FFu)
                                    : lumi_vm_signed(0xFF0000FFu),
                  change_alpha(!g->mode_pitch ? 0 : g->mode_mpe ? 0x33FF00 : 0xFFFF00, alpha));
    display_octave_buttons(c);
}

/* scaleFunc127: 1..127 onto the velocity range, in a straight line. */
static int32_t scale_velocity(lumi_vm_call *c, int32_t v)
{
    return clamp_i(1, 127,
                   add(config(c, MIN_VELOCITY),
                       quo(mul(sub(config(c, MAX_VELOCITY), config(c, MIN_VELOCITY)), sub(v, 1)), 126)));
}

static void key_strike(lumi_vm_call *c, int32_t index, int32_t z, int32_t vz)
{
    lumi_custom *g = &c->vm->custom;
    int32_t note, chan, scaled, first, pitch, not_mpe, not_bender;

    (void)z;
    if (g->config_armed) {
        render_config_page(c, index);
        return;
    }
    note = get_note(c, index);
    /* Fixed (script): a key whose note lies outside MIDI's does nothing; the program sent
     * the note's low 7 bits. */
    if (SCRIPT_FIX && (note < 0 || note > 127))
        return;
    chan = assign_channel(c, note);
    scaled = scale_velocity(c, vz);
    put(c, CHANNEL, index, chan);
    send_note(c, 0x90, chan, note, scaled);
    if (get(c, NOTES, g->channel_at_key) < 0) {
        pressure_now(c, chan, 0);
        g->channel_at_value = 0;
        g->channel_at_key = index;
    }
    put(c, NOTES, index, note);
    put(c, VELOCITIES, index, scaled);
    put(c, AT_CURRENT, index, 0);
    put(c, AT_GOAL, index, 0);
    /* The bend starts centred with no note on, no pitch or MPE; else it takes the bender's. */
    first = g->key_on_forward == 0 || g->mode_pitch == 0 || g->mode_mpe != 0;
    if (first) {
        put(c, BEND_CURRENT, index, CENTRE256);
    } else {
        pitch = g->mode_pitch != 0;
        not_mpe = g->mode_mpe == 0;
        not_bender = !is_pitch_bender(c, index);
        if (pitch && not_mpe && not_bender && g->last_pitch_bender > -1)
            put(c, BEND_CURRENT, index, get(c, BEND_CURRENT, g->last_pitch_bender));
    }
    put(c, BEND_GOAL, index, 8192);
    put(c, LOOP_TIMES, index, sub(sub(milliseconds(c), 25), 2));
    g->key_on_forward |= shl(1, index);
    g->key_on_backward |= shl(1, sub(24, index));
    set_pitch_bending_key(c);
    /* The pressure sent regardless of the loop, which sends only a change. */
    poly_now(c, index, chan, note, 0);
    note_event_loop(c, index, note, get(c, CHANNEL, index), 1);
}

static void key_press(lumi_vm_call *c, int32_t index, int32_t z, int32_t vz)
{
    lumi_custom *g = &c->vm->custom;
    int32_t scaled, note;

    (void)vz;
    if (g->config_armed)
        return;
    if (get(c, NOTES, index) < 0)
        return;
    if (SCRIPT_FIX) {
        /* Fixed (script): the product in 64 bits, where 32 overflowed past a pressure range's
         * reach. */
        int64_t product = ((int64_t)z - config(c, MIN_PRESSURE)) * 127 * g->inverse_pressure;

        scaled = product <= 0 ? 0 : product >> 20 >= 127 ? 127 : (int32_t)(product >> 20);
    } else {
        scaled = clamp_i(0, 127, asr(mul(mul(sub(z, config(c, MIN_PRESSURE)), 127), g->inverse_pressure), 20));
    }
    put(c, AT_GOAL, index, scaled);
    if (g->event_loop_off && g->mode_pressure) {
        note = get(c, NOTES, index) > -1 ? get(c, NOTES, index) : get_note(c, index);
#if LUMI_NATIVE_FRAME_RATE
        poly_paced(c, index, get(c, CHANNEL, index), note, scaled);
#else
        send_aftertouch(c, get(c, CHANNEL, index), note, scaled);
#endif
    }
}

static void key_lift(lumi_vm_call *c, int32_t index, int32_t z, int32_t vz)
{
    lumi_custom *g = &c->vm->custom;
    int32_t note, chan;

    (void)z;
    if (get(c, NOTES, index) < 0)
        return;
    note = get(c, NOTES, index) > -1 ? get(c, NOTES, index) : get_note(c, index);
    chan = get(c, CHANNEL, index);
    send_note(c, 0x80, chan, note, vz);
    deassign_channel(c, note, chan);
    put(c, VELOCITIES, index, 0);
    put(c, NOTES, index, -1);
    put(c, AT_CURRENT, index, 0);
    put(c, AT_GOAL, index, 0);
    put(c, BEND_CURRENT, index, CENTRE256);
    put(c, BEND_GOAL, index, 8192);
    g->key_on_forward &= ~shl(1, index);
    g->key_on_backward &= ~shl(1, sub(24, index));
    set_pitch_bending_key(c);
    if (g->last_pitch_bender == index)
        g->last_pitch_bender = -1;
}

/* keyMove: every held key's, every 20 frames, about 50 times a second (every frame at frame
 * rate), moving or not. */
static void key_move(lumi_vm_call *c, int32_t key, int32_t pitchbend, int32_t aftertouch)
{
    lumi_custom *g = &c->vm->custom;
    int32_t time = milliseconds(c), range, delta, abs_delta, scaled, pitch, bender;

    (void)aftertouch;
    if (get(c, NOTES, key) < 0 || g->config_armed)
        return;
    range = config(c, BEND_RANGE);
    delta = clamp_i(-8192, 8192, mul(sub(pitchbend, 8192), range));
    abs_delta = abs_i(delta);
    if (abs_delta >= config(c, MIN_BEND)) {
        if (SCRIPT_FIX) {
            /* Fixed (script): the product in 64 bits, as at keyPress. */
            int64_t product = ((int64_t)abs_delta - config(c, MIN_BEND)) * 8192 * g->inverse_bend;

            scaled = product <= 0 ? 0 : product >> 17 >= 8192 ? 8192 : (int32_t)(product >> 17);
        } else {
            scaled = clamp_i(0, 8192, asr(mul(mul(sub(abs_delta, config(c, MIN_BEND)), 8192), g->inverse_bend), 17));
        }
        delta = mul(delta < 0 ? -1 : 1, scaled);
    } else {
        delta = 0;
    }
    put(c, BEND_GOAL, key, g->mode_pitch ? clamp_i(0, 16383, add(8192, delta)) : 8192);
    if (g->event_loop_off) {
        /* Fixed (script): the key's loop time kept while the loop is off, so that turning it
         * on does not lift every held key as stuck. */
        if (SCRIPT_FIX)
            put(c, LOOP_TIMES, key, time);
        pitch = g->mode_pitch != 0;
        bender = is_pitch_bender(c, key);
        if (pitch && bender) {
#if LUMI_NATIVE_FRAME_RATE
            bend_paced(c, get(c, CHANNEL, key), get(c, BEND_GOAL, key));
#else
            send_pitch_bend(c, get(c, CHANNEL, key), get(c, BEND_GOAL, key));
#endif
        }
    } else {
        note_event_loop(c, key, get(c, NOTES, key) > -1 ? get(c, NOTES, key) : get_note(c, key),
                        get(c, CHANNEL, key), 0);
    }
}

/* noteEventLoop: the key's bend and pressure a step towards their goals, at most the
 * throttle's rate times the time since the key's last step (at most 60 ms), and sent. strike:
 * keyStrike's call, whose sends are the program's at either rate. */
static void note_event_loop(lumi_vm_call *c, int32_t key, int32_t note, int32_t chan, int strike)
{
    lumi_custom *g = &c->vm->custom;
    int32_t time = milliseconds(c), dt, pitch, not_mpe, not_bender, mpe, bender, do_pitch, need, step, cur, value;

    if (LUMI_NATIVE_FRAME_RATE && !strike) {
        /* At frame rate: no step within the key's millisecond. */
        dt = sub(time, get(c, LOOP_TIMES, key));
        if (dt <= 0)
            return;
        dt = dt > 60 ? 60 : dt;
    } else {
        dt = clamp_i(1, 60, sub(time, get(c, LOOP_TIMES, key)));
    }
    put(c, LOOP_TIMES, key, time);

    /* pitch */
    pitch = g->mode_pitch != 0;
    not_mpe = g->mode_mpe == 0;
    not_bender = !is_pitch_bender(c, key);
    if (pitch && not_mpe && not_bender && g->last_pitch_bender > -1) {
        put(c, BEND_CURRENT, key, get(c, BEND_CURRENT, g->last_pitch_bender));
    } else {
        mpe = g->mode_mpe;
        bender = is_pitch_bender(c, key);
        do_pitch = (mpe | bender) != 0 && g->mode_pitch != 0;
        need = g->mode_pitch ? sub(shl(get(c, BEND_GOAL, key), 8), get(c, BEND_CURRENT, key)) : 0;
        step = g->mode_pitch ? mul(dt, g->bend_rate) : 0;
        cur = get(c, BEND_CURRENT, key);
        put(c, BEND_CURRENT, key, clamp_i(sub(cur, step), add(cur, step), add(cur, need)));
        /* Without pitch the bend goes back to the centre. */
        if (do_pitch || !g->mode_pitch) {
            value = clamp_i(0, 16383, asr(get(c, BEND_CURRENT, key), 8));
#if LUMI_NATIVE_FRAME_RATE
            if (!strike)
                bend_paced(c, chan, value);
            else
#endif
                bend_now(c, chan, value);
        }
    }

    /* pressure */
    need = g->mode_pressure ? sub(shl(get(c, AT_GOAL, key), 8), get(c, AT_CURRENT, key)) : 0;
    step = mul(dt, g->pressure_rate);
    cur = get(c, AT_CURRENT, key);
    put(c, AT_CURRENT, key, clamp_i(sub(cur, step), add(cur, step), add(cur, need)));
#if LUMI_NATIVE_FRAME_RATE
    if (!strike) {
        /* The leader's choice as the program's; the sends by value, change or not. */
        if (g->mode_pressure && need && !g->mode_poly) {
            value = asr(get(c, AT_CURRENT, key), 8);
            if ((g->channel_at_key == key) | (value > g->channel_at_value) | (get(c, NOTES, g->channel_at_key) < 0)) {
                g->channel_at_value = value;
                g->channel_at_key = key;
            }
            put(c, AT_CURRENT, key, shl(g->channel_at_value, 8));
        }
        if (g->mode_pressure && g->mode_poly)
            poly_paced(c, key, chan, note, asr(get(c, AT_CURRENT, key), 8));
        else if (g->mode_pressure && g->channel_at_key == key)
            pressure_paced(c, chan, g->channel_at_value);
        return;
    }
#endif
    if (g->mode_pressure && need) {
        if (g->mode_poly) {
            poly_now(c, key, chan, note, asr(get(c, AT_CURRENT, key), 8));
        } else {
            value = asr(get(c, AT_CURRENT, key), 8);
            if ((g->channel_at_key == key) | (value > g->channel_at_value) | (get(c, NOTES, g->channel_at_key) < 0)) {
                g->channel_at_value = value;
                g->channel_at_key = key;
                pressure_now(c, chan, g->channel_at_value);
            }
            put(c, AT_CURRENT, key, shl(g->channel_at_value, 8));
        }
    }
}

/* detectStuckNotes: a held key without a loop step for half a second is lifted. */
static void detect_stuck_notes(lumi_vm_call *c)
{
    int32_t key;

    if (c->vm->custom.event_loop_off)
        return;
    for (key = 0; key < KEYS; ++key) {
        if (get(c, NOTES, key) < 0)
            continue;
        if (sub(milliseconds(c), get(c, LOOP_TIMES, key)) > 500)
            key_lift(c, key, 0, 0);
    }
}

/* getNote */
static int32_t get_note(lumi_vm_call *c, int32_t key)
{
    return add(add(48, mul(add(c->vm->custom.current_octave, config(c, TOPOLOGY_OCTAVE)), 12)), key);
}

/* The settings pages. */
enum {
    PAGES = 11,
    PAGE_BRIGHTNESS = 0,
    PAGE_VELOCITY_L = 1,
    PAGE_VELOCITY_U = 2,
    PAGE_VELOCITY_CURVE = 3,
    PAGE_PRESSURE_L = 4,
    PAGE_PRESSURE_U = 5,
    PAGE_PRESSURE_D = 6,
    PAGE_BEND_L = 7,
    PAGE_BEND_U = 8,
    PAGE_BEND_D = 9,
    PAGE_MODES = 10
};

/* keyVelocity: 0 at the lowest key, 64 at key 12, 127 at the highest. */
static int32_t key_velocity(int32_t key)
{
    return key < 12 ? quo(add(mul(16, key), 1), 3) : add(64, quo(add(mul(63, sub(key, 12)), 5), 11));
}

/* velocityCurve: the firmware's curve (LUMI_FIX_V14), the same integers. */
static int32_t velocity_curve(int32_t v, int32_t mark)
{
    int32_t u, n;

    if (v < mark)
        return quo(add(mul(v, add(mul(sub(128, mark), mark), mul(sub(mark, 64), v))), quo(mul(mark, mark), 2)),
                   mul(mark, mark));
    u = sub(127, v);
    n = sub(127, mark);
    return sub(127, quo(add(mul(u, add(mul(sub(126, n), n), mul(sub(n, 63), u))), quo(mul(n, n), 2)), mul(n, n)));
}

/* initiateConfigArming */
static void initiate_config_arming(lumi_vm_call *c)
{
    int32_t i;

    for (i = 0; i < KEYS; ++i) {
        if (get(c, NOTES, i) > -1)
            key_lift(c, i, 0, 0);
        fill_pixel(c, 0, i, 0);
    }
    /* The octave buttons: confirm and cancel. */
    fill_pixel(c, lumi_vm_signed(0xFFFF00FFu), 0, 1);
    fill_pixel(c, lumi_vm_signed(0xFFFFFF00u), 1, 1);
    render_config_page(c, -1);
}

/* handleConfigButtonDown */
static void config_button_down(lumi_vm_call *c, int32_t index)
{
    lumi_custom *g = &c->vm->custom;

    if (index == 1) {
        g->config_armed = 0; /* cancelled */
    } else if (index == 2) {
        g->config_page = rem(add(g->config_page, 1), PAGES);
        render_config_page(c, -1);
    }
}

/* configRepaint */
static void config_repaint(lumi_vm_call *c)
{
    lumi_custom *g = &c->vm->custom;
    int32_t i, modulus, phase;

    g->paint_blinker = add(g->paint_blinker, 1);
    if (g->paint_blinker >= 20)
        g->paint_blinker = 0;
    if (g->paint_blinker < 10) {
        fill_pixel(c, lumi_vm_signed(0xFF0044FFu), 1, 1);
        fill_pixel(c, 0, 0, 1);
    } else {
        fill_pixel(c, 0, 1, 1);
        fill_pixel(c, lumi_vm_signed(0xFFFFFF00u), 0, 1);
    }
    if (g->paint_key > -1) {
        if (rem(quo(g->paint_blinker, 5), 2) == 0)
            fill_pixel(c, lumi_vm_signed(0xFF000000u), g->paint_key, 0);
        else
            fill_pixel(c, g->paint_colour, g->paint_key, 0);
    }
    if (g->paint_sawtooth) {
        g->paint_wave = add(g->paint_wave, 1);
        for (i = 0; i < g->paint_key; ++i) {
            modulus = max_i(1, quo(mul(add(g->paint_key, 5), 20), 24));
            phase = sub(255, quo(mul(rem(sub(g->paint_wave, i), modulus), 255), modulus));
            fill_pixel(c, blend(lumi_vm_signed(0xFF000000u), change_alpha(g->paint_colour, phase)), i, 0);
        }
    }
}

/* keyIndexToConfigValue */
static int32_t key_to_value(int32_t index, int32_t minv, int32_t maxv)
{
    return add(minv, quo(mul(index, sub(maxv, minv)), 23));
}

/* configValueToKeyIndex: + 1 for the hysteresis of the integer divisions there and back. */
static int32_t value_to_key(int32_t value, int32_t minv, int32_t maxv)
{
    int32_t ret = quo(mul(sub(value, minv), 23), sub(maxv, minv));
    int32_t hysteresis = key_to_value(ret, minv, maxv) != value ? 1 : 0;

    return sub(value, minv) < quo(sub(maxv, minv), 23)
               ? 0
               : clamp_i(0, 23, add(quo(mul(sub(value, minv), 23), sub(maxv, minv)), hysteresis));
}

/* setOrderedLocalConfig */
static void set_ordered(lumi_vm_call *c, int32_t blink, int32_t lower, int32_t upper, int32_t value)
{
    if (blink == 0)
        set_config(c, lower, value);
    else if (blink == 1)
        set_config(c, upper, value);
}

/* renderConfigPage: the page drawn, and a struck key's setting taken (strike > -1). */
static void render_config_page(lumi_vm_call *c, int32_t strike)
{
    lumi_custom *g = &c->vm->custom;
    int32_t lower = 0, upper = 0, colour = 0, lower_bound = 0, upper_bound = 0, blink = 0, id_lower = 0,
            id_upper = 0, lower_key, upper_key, i, mark, v, m, key0, state;

    if (g->config_page == PAGE_VELOCITY_CURVE) {
        /* Each key as bright as the curve makes its velocity; the key struck becomes the
         * mark, its neighbour at either end. */
        g->paint_sawtooth = 0;
        if (strike > -1) {
            set_config(c, VELOCITY_MARK, key_velocity(clamp_i(1, 22, strike)));
            send_to_cluster(c, VELOCITY_MARK);
        }
        mark = config(c, VELOCITY_MARK);
        if (mark < 1 || mark > 126)
            mark = 64;
        for (i = 0; i < KEYS; ++i) {
            v = key_velocity(i);
            if (v <= mark)
                g->paint_key = i;
            fill_pixel(c,
                       blend(lumi_vm_signed(0xFF000000u),
                             change_alpha(lumi_vm_signed(0xFFFF00FFu), quo(mul(velocity_curve(v, mark), 255), 127))),
                       i, 0);
        }
        g->paint_colour = lumi_vm_signed(0xFFFF00FFu);
    } else if (g->config_page < PAGE_MODES) {
        g->paint_sawtooth = 0;
        if (g->config_page == PAGE_BRIGHTNESS) {
            blink = 1;
            lower_bound = 0;
            upper_bound = 100;
            lower = 0;
            upper = config(c, BRIGHTNESS);
            colour = lumi_vm_signed(0xFFFFFFFFu);
            id_lower = -1;
            id_upper = BRIGHTNESS;
        } else if (g->config_page == PAGE_VELOCITY_L || g->config_page == PAGE_VELOCITY_U) {
            blink = g->config_page - PAGE_VELOCITY_L;
            lower_bound = 0;
            upper_bound = 127;
            lower = config(c, MIN_VELOCITY);
            upper = config(c, MAX_VELOCITY);
            colour = lumi_vm_signed(0xFFFF00FFu);
            id_lower = MIN_VELOCITY;
            id_upper = MAX_VELOCITY;
        } else if (g->config_page == PAGE_PRESSURE_L || g->config_page == PAGE_PRESSURE_U) {
            blink = g->config_page - PAGE_PRESSURE_L;
            lower_bound = 0;
            upper_bound = 127;
            lower = config(c, MIN_PRESSURE);
            upper = config(c, MAX_PRESSURE);
            colour = lumi_vm_signed(0xFF00FFFFu);
            id_lower = MIN_PRESSURE;
            id_upper = MAX_PRESSURE;
        } else if (g->config_page == PAGE_PRESSURE_D) {
            g->paint_sawtooth = 1;
            blink = 1;
            lower_bound = 1;
            upper_bound = 24;
            lower = 1;
            upper = config(c, THROTTLE_PRESSURE);
            colour = lumi_vm_signed(0xFF00FFFFu);
            id_lower = -1;
            id_upper = THROTTLE_PRESSURE;
        } else if (g->config_page == PAGE_BEND_L || g->config_page == PAGE_BEND_U) {
            blink = g->config_page - PAGE_BEND_L;
            lower_bound = 1;
            upper_bound = 8192;
            lower = config(c, MIN_BEND);
            upper = config(c, MAX_BEND);
            colour = lumi_vm_signed(0xFFFFFF00u);
            id_lower = MIN_BEND;
            id_upper = MAX_BEND;
        } else if (g->config_page == PAGE_BEND_D) {
            g->paint_sawtooth = 1;
            blink = 1;
            lower_bound = 1;
            upper_bound = 24;
            lower = 1;
            upper = config(c, THROTTLE_BEND);
            colour = lumi_vm_signed(0xFFFFFF00u);
            id_lower = -1;
            id_upper = THROTTLE_BEND;
        }
        lower_key = value_to_key(lower, lower_bound, upper_bound);
        upper_key = value_to_key(upper, lower_bound, upper_bound);
        for (i = 0; i < KEYS; ++i)
            fill_pixel(c, i < lower_key || i > upper_key ? lumi_vm_signed(0xFF000000u) : colour, i, 0);
        g->paint_colour = colour;
        g->paint_key = blink == 0 ? lower_key : upper_key;
        if (strike > -1) {
            set_ordered(c, blink, id_lower, id_upper, key_to_value(strike, lower_bound, upper_bound));
            on_after_config(c);
            if (ended(c))
                return;
            if (id_lower > -1)
                send_to_cluster(c, id_lower);
            if (id_upper > -1)
                send_to_cluster(c, id_upper);
            render_config_page(c, -1);
        }
    } else {
        /* The modes' settings: per mode its pitch key, its select key and its pressure key. */
        g->paint_sawtooth = 0;
        g->paint_key = -1;
        clear_display(c);
        for (m = 0; m < 4; ++m) {
            key0 = m * 7; /* 0, 7, 14, 21 */
            if (g->current_mode == m) {
                g->paint_colour = lumi_vm_signed(0xFFFFFFFFu);
                g->paint_key = key0 + 1;
            }
            if (strike == key0) {
                state = rem(add(!mode_pitch(c, m) ? 0 : mode_mpe(c, m) == 0 ? 1 : 2, 1), 3);
                set_config(c, 102 + 7 * m, state != 0);
                set_config(c, 101 + 7 * m, state == 1 ? 0 : 1);
            }
            if (strike == key0 + 2) {
                state = rem(add(!mode_pressure(c, m) ? 0 : mode_poly(c, m) == 1 ? 2 : 1, 1), 3);
                set_config(c, 103 + 7 * m, state != 0);
                set_config(c, MODE0_POLY + m, state == 1 ? 0 : 1);
            }
            if (strike == key0 + 1) {
                g->current_mode = m - 1;
                button_up(c, 0); /* the mode button's press */
                if (ended(c))
                    return;
            }
            fill_pixel(c,
                       !mode_pitch(c, m)         ? lumi_vm_signed(0xFF558855u)
                       : mode_mpe(c, m) == 1     ? lumi_vm_signed(0xFFFFFF00u)
                                                 : lumi_vm_signed(0xFFFFAA00u),
                       key0, 0);
            fill_pixel(c, lumi_vm_signed(0xFFAAAAAAu), key0 + 1, 0);
            fill_pixel(c,
                       !mode_pressure(c, m) ? lumi_vm_signed(0xFF555588u)
                       : mode_poly(c, m)    ? lumi_vm_signed(0xFF00EEFFu)
                                            : lumi_vm_signed(0xFF4444DDu),
                       key0 + 2, 0);
            check_mode(c);
            if (ended(c))
                return;
        }
    }
}

/* The handlers the shell runs (lumi_native.c): each from a cleared fault. */

void lumi_custom_initialise(lumi_vm_call *c)
{
#if LUMI_NATIVE_FRAME_RATE
    lumi_custom *g = &c->vm->custom;
    unsigned int i;

    for (i = 0; i < 16; ++i)
        g->sent_bend[i].value = g->sent_pressure[i].value = -1;
    for (i = 0; i < KEYS; ++i)
        g->sent_poly[i].value = -1;
#endif
    c->vm->custom.fault = 0;
    initialise(c);
}

void lumi_custom_repaint(lumi_vm_call *c)
{
    c->vm->custom.fault = 0;
    repaint(c);
}

void lumi_custom_button(lumi_vm_call *c, uint32_t index, int down)
{
    c->vm->custom.fault = 0;
    if (down)
        button_down(c, lumi_vm_signed(index));
    else
        button_up(c, lumi_vm_signed(index));
}

void lumi_custom_key(lumi_vm_call *c, uint32_t id, uint32_t key, uint32_t b, uint32_t d)
{
    int32_t k = lumi_vm_signed(key), x = lumi_vm_signed(b), y = lumi_vm_signed(d);

    c->vm->custom.fault = 0;
    switch (id) {
    case 9:
        key_strike(c, k, x, y);
        break;
    case 10:
        key_press(c, k, x, y);
        break;
    case 11:
        key_move(c, k, x, y);
        break;
    default:
        key_lift(c, k, x, y);
        break;
    }
}

#else
typedef int lumi_custom_unused;
#endif
