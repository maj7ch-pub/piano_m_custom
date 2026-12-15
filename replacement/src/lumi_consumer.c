#include "lumi_checks.h"
#include "lumi_diag.h"
#include "lumi_consumer.h"
#include "lumi_fix.h"
#include "lumi_f32.h"

#include <stddef.h>

/* In the VM's image, at stock's addresses: the acknowledgement's sequence,
 * countdown and period (u16 each), and the initialise/v flag.
 */
#define ACK (0x2000400Cu - LUMI_VM_OBJECT)
#define INITIALISE (0x20004013u - LUMI_VM_OBJECT)
/* The records whose bytes lie inside the topology image. */
#define IMAGE_RECORDS ((LUMI_TOPOLOGY_SIZE - LUMI_TOPOLOGY_RECORD) / LUMI_TOPOLOGY_RECORD_SIZE)
#define LEVEL 0x15      /* record byte: 0..100, sent as 0..31 */
#define BRIGHTNESS 0x24 /* the config id of the LEDs' brightness, percent */
#define STEP 0.002f     /* the brightness change per call */

static uint16_t load16(const uint8_t *at)
{
    return (uint16_t)(at[0] | at[1] << 8);
}

static void store16(uint8_t *at, uint16_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
}

static uint32_t load32(const uint8_t *at)
{
    return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* Stock 0x08025D18. */
static int32_t load(int32_t *word)
{
    return __atomic_load_n(word, __ATOMIC_SEQ_CST);
}

static int room(lumi_consumer *c, int32_t bits)
{
    return lumi_packet_large_room(&c->packet, bits);
}

static void put(lumi_consumer *c, uint32_t value, int32_t bits)
{
    lumi_packet_large_bits(&c->packet, value, bits);
}

void lumi_consumer_init(lumi_consumer *consumer)
{
    unsigned int i;

    for (i = 0; i < LUMI_SENSOR_KEYS; ++i) {
        consumer->decoded[i].side[0] = consumer->decoded[i].side[1] = 0.0f;
        consumer->pairs[i] = consumer->decoded[i];
    }
    for (i = 0; i < 3; ++i) {
        consumer->reference[i] = 0.0f;
        consumer->button_changed[i] = consumer->button_down[i] = 0;
    }
    consumer->ready = 0;
    consumer->frames = 0;
    consumer->send = 0;
    consumer->topology_started = consumer->topology_sent = 0;
    consumer->brightness = 1.0f;
    for (i = 0; i < LUMI_PACKET_LARGE_SIZE; ++i)
        consumer->packet.data[i] = 0;
    consumer->packet.index = consumer->packet.bit = 0;
}

/* Record i, NULL past the image. */
static uint8_t *record_at(lumi_topology *topology, unsigned int i)
{
    return i < IMAGE_RECORDS ? lumi_topology_record(topology, i) : NULL;
}

/* Stock 0x0802B99C, 0x08026E50: the index byte of the record with this uid,
 * else 0. Uid 0 is never found.
 */
static int device_of(lumi_topology *topology, uint32_t uid, uint32_t *device)
{
    const uint8_t *record;
    unsigned int count = lumi_topology_count(topology), i;

    *device = 0;
    if (uid == 0)
        return LUMI_KEYS_OK;
    for (i = 0; i < count; ++i) {
        record = record_at(topology, i);
        if (record == NULL)
            return LUMI_KEYS_UNSUPPORTED; /* the search reads a uid past the image */
        if (load32(record + LUMI_TOPOLOGY_UID) == uid) {
            *device = record[LUMI_TOPOLOGY_INDEX];
            break;
        }
    }
    return LUMI_KEYS_OK;
}

/* The type, 1 (8 bits), the record count (7) and the link count (8), when
 * there is room for them and all the records and links.
 */
static int header(lumi_consumer *c, uint32_t type, uint8_t records, uint8_t links)
{
    if (!room(c, 0x76 * records + 0x18 * links + 0x1E))
        return 0;
    put(c, type, 7);
    put(c, 1, 8);
    put(c, records, 7);
    put(c, links, 8);
    return 1;
}

/* One record's string: the type, the index byte, the length up to limit with
 * the first zero byte counted, the bytes. 0 without room.
 */
static int put_string(lumi_consumer *c, const uint8_t *record, unsigned int offset, unsigned int limit,
                      uint32_t type)
{
    unsigned int length = 0, i;

    while (length < limit - 1 && record[offset + length] != 0)
        ++length;
    ++length;
    if (!room(c, (int32_t)(7 * length + 0x15)))
        return 0;
    put(c, type, 7);
    put(c, record[LUMI_TOPOLOGY_INDEX], 7);
    put(c, length, 7);
    for (i = 0; i < length; ++i)
        put(c, record[offset + i], 7);
    return 1;
}

/* The strings of up to 6 records from the cursor on, while there is room. */
static int put_strings(lumi_consumer *c, lumi_topology *topology, unsigned int cursor, unsigned int offset,
                       unsigned int limit, uint32_t type)
{
    uint8_t *image = topology->image, *record;
    unsigned int count = image[LUMI_TOPOLOGY_COUNT], i = image[cursor], end;

    if (i >= count)
        return LUMI_KEYS_OK;
    end = (uint8_t)(count - i <= 6 ? count : i + 6);
    for (; i < end; ++i) {
        record = record_at(topology, i);
        if (record == NULL)
            return LUMI_KEYS_UNSUPPORTED;
        if (!put_string(c, record, offset, limit, type))
            break;
        ++image[cursor];
    }
    return LUMI_KEYS_OK;
}

/* Stock 0x08026694..0x08026A50, 0x08026DA4..0x08026E14: *done 0 when nothing
 * was due or there was no room, for the config part.
 */
static int topology_part(lumi_consumer *c, const lumi_consumer_env *env, int *done)
{
    lumi_topology *topology = env->topology;
    uint8_t *image = topology->image, *record, *link;
    uint8_t count = image[LUMI_TOPOLOGY_COUNT], records = image[LUMI_TOPOLOGY_SENT_RECORDS];
    uint8_t links_sent = image[LUMI_TOPOLOGY_SENT_LINKS], name = image[LUMI_TOPOLOGY_SENT_NAME];
    uint8_t version = image[LUMI_TOPOLOGY_SENT_VERSION], more_records, more_links, index;
    uint16_t links = load16(image + LUMI_TOPOLOGY_LINK_COUNT);
    uint32_t tick = env->tick, i, k, a, b;
    int32_t left;
    int status;

    *done = 0;
    if (((records | links_sent) != 0 && (records < count || links_sent < links)) ||
        (name != 0 && name < count) || (version != 0 && version < count)) {
        if (c->topology_started + 0x20 > tick)
            return LUMI_KEYS_OK;
    } else if (count != 0 && env->in->topology_due != 0 && c->topology_started + 1000 <= tick) {
        env->in->topology_due = 0;
        c->topology_started = tick;
    } else {
        return LUMI_KEYS_OK;
    }
    c->topology_sent = tick;
    left = (int32_t)count - records;
    more_records = (uint8_t)(left >= 6 ? 6 : left);
    left = (int32_t)links - links_sent;
    more_links = (uint8_t)(left >= 24 ? 24 : left);
    if ((records | links_sent) != 0) {
        if (!header(c, 4, more_records, more_links))
            return LUMI_KEYS_OK;
    } else if (name != 0 && name < count) {
        if (256 - (c->packet.index + (c->packet.bit > 0)) <= 0x17)
            return LUMI_KEYS_OK;
    } else if (version != 0 && version < count) {
        if (256 - (c->packet.index + (c->packet.bit > 0)) <= 0x22)
            return LUMI_KEYS_OK;
    } else if (!header(c, 1, more_records, more_links)) {
        return LUMI_KEYS_OK;
    }
    *done = 1;

    for (i = 0; i < more_records; ++i) {
        record = record_at(topology, image[LUMI_TOPOLOGY_SENT_RECORDS] + i);
        if (record == NULL)
            return LUMI_KEYS_UNSUPPORTED;
        if (!lumi_topology_valid(record))
            continue;
        index = record[LUMI_TOPOLOGY_INDEX] == 0x7E ? 0 : record[LUMI_TOPOLOGY_INDEX];
        if (!room(c, 0x76))
            continue;
        for (k = 0; k < 16; ++k)
            put(c, record[LUMI_TOPOLOGY_SERIAL + k], 7);
        put(c, index, 7);
        left = lumi_vfp_i32(lumi_vfp_mul(lumi_vfp_div((float)record[LEVEL], 100.0f), 31.0f));
        put(c, (uint32_t)(left < 0 ? 0 : left > 31 ? 31 : left), 5);
        put(c, record[LUMI_TOPOLOGY_FLAGS], 1);
    }
    for (i = 0; i < more_links; ++i) {
        link = image + LUMI_TOPOLOGY_LINKS +
               LUMI_TOPOLOGY_LINK_SIZE * ((i + image[LUMI_TOPOLOGY_SENT_LINKS]) & 0xFFFF);
        if ((status = device_of(topology, load32(link), &a)) != LUMI_KEYS_OK ||
            (status = device_of(topology, load32(link + 4), &b)) != LUMI_KEYS_OK)
            return status;
        if (!room(c, 0x18))
            continue;
        put(c, a, 7);
        put(c, link[8], 5);
        put(c, b, 7);
        put(c, link[9], 5);
    }
    image[LUMI_TOPOLOGY_SENT_RECORDS] = (uint8_t)(image[LUMI_TOPOLOGY_SENT_RECORDS] + more_records);
    image[LUMI_TOPOLOGY_SENT_LINKS] = (uint8_t)(image[LUMI_TOPOLOGY_SENT_LINKS] + more_links);
    if (image[LUMI_TOPOLOGY_SENT_RECORDS] != count || image[LUMI_TOPOLOGY_SENT_LINKS] != links)
        return LUMI_KEYS_OK;
    if (!((name != 0 && count > name) || (version != 0 && count > version)) &&
        (more_records == 6 || more_links == 24)) {
        put(c, 5, 7);
        put(c, 1, 8);
    }
    if ((status = put_strings(c, topology, LUMI_TOPOLOGY_SENT_NAME, LUMI_TOPOLOGY_NAME, 20, 6)) != LUMI_KEYS_OK ||
        (status = put_strings(c, topology, LUMI_TOPOLOGY_SENT_VERSION, LUMI_TOPOLOGY_VERSION, 32, 7)) !=
            LUMI_KEYS_OK)
        return status;
    if (image[LUMI_TOPOLOGY_SENT_NAME] == count && image[LUMI_TOPOLOGY_SENT_VERSION] == count) {
        image[LUMI_TOPOLOGY_SENT_RECORDS] = image[LUMI_TOPOLOGY_SENT_LINKS] = 0;
        image[LUMI_TOPOLOGY_SENT_NAME] = image[LUMI_TOPOLOGY_SENT_VERSION] = 0;
    }
    return LUMI_KEYS_OK;
}

/* Stock 0x08026AAA..0x08026B8C, 0x08026CFA..0x08026D66: the active entries,
 * every 107 ms. *flag 1 when an entry or the end message went.
 */
static int config_part(lumi_consumer *c, const lumi_consumer_env *env, uint8_t *flag)
{
    lumi_config *config = env->config;
    const lumi_config_entry *entry;
    uint32_t tick = env->tick, active = 0, seen, left, i;
    int status;

    *flag = 0;
    if (env->vm->image[INITIALISE] != 0 || !config->sync || tick < config->sync_due + 0x6B)
        return LUMI_KEYS_OK;
    i = (uint32_t)config->sync_index;
    config->sync_due = tick;
    if (i == 0 && (status = lumi_config_mode(config, 0, tick)) != LUMI_KEYS_OK)
        return status;
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        active += config->table.entries[i].active != 0;
    if (!config->sync)
        return LUMI_KEYS_OK;
    if (config->sync_index == 0 && room(c, 11)) {
        put(c, 0x18, 7);
        put(c, 9, 4);
    }
    if ((uint32_t)config->sync_index >= active) {
        *flag = (uint8_t)room(c, 11);
        if (*flag) {
            put(c, 0x18, 7);
            put(c, 7, 4);
            config->sync = 0;
            config->sync_index = 0;
        }
        return LUMI_KEYS_OK;
    }
    for (left = 6; (uint32_t)config->sync_index < active && (left = (left - 1) & 0xFF) != 0;) {
        entry = NULL;
        for (i = seen = 0; i < LUMI_CONFIG_ENTRIES && entry == NULL; ++i)
            if (config->table.entries[i].active != 0 && seen++ == (uint32_t)config->sync_index)
                entry = &config->table.entries[i];
        if (entry == NULL || !room(c, 0x73))
            return LUMI_KEYS_OK;
        put(c, 0x18, 7);
        put(c, 4, 4);
        put(c, entry->id, 8);
        put(c, (uint32_t)entry->value, 32);
        put(c, (uint32_t)entry->min, 32);
        put(c, (uint32_t)entry->max, 32);
        ++config->sync_index;
        *flag = 1;
    }
    return LUMI_KEYS_OK;
}

/* Stock 0x08026A52..0x08026AA8, 0x08026B8E. */
static void ack_part(lumi_consumer *c, const lumi_consumer_env *env, uint8_t flag)
{
    uint8_t *ack = env->vm->image + ACK;
    uint16_t sequence = load16(ack), countdown, period;

    if (sequence != 0xFFFF) {
        countdown = (uint16_t)(load16(ack + 2) - 1);
        store16(ack + 2, countdown);
        if (countdown == 0) {
            period = load16(ack + 4);
            store16(ack + 2, period);
            if (period < 1000)
                store16(ack + 4, (uint16_t)(period + 100));
            if (room(c, 0x11)) {
                put(c, 2, 7);
                put(c, sequence, 10);
            }
            c->send = 1;
            return;
        }
    }
    if (flag)
        c->send = 1;
}

/* Stock 0x08026B94..0x08026BEA. */
static void buttons_part(lumi_consumer *c)
{
    uint32_t b;

    for (b = 0; b < 3; ++b) {
        if (!c->button_changed[b])
            continue;
        if (room(c, 0x18)) {
            /* Stock 0x0802B140: the type, then 0 as 5 bits. */
            put(c, c->button_down[b] ? 0x20 : 0x21, 7);
            put(c, 0, 5);
            put(c, b, 12);
        }
        c->button_changed[b] = 0;
        c->send = 1;
    }
}

static int report(lumi_consumer *c, const lumi_consumer_env *env)
{
    uint8_t flag = env->vm->api;
    int done, status;

    lumi_packet_large_begin_timed(&c->packet, 0, env->in->device);
    if ((status = topology_part(c, env, &done)) != LUMI_KEYS_OK)
        return status;
    if (!done && (status = config_part(c, env, &flag)) != LUMI_KEYS_OK)
        return status;
    ack_part(c, env, flag);
    buttons_part(c);
    return LUMI_KEYS_OK;
}

#define RESYNC (-1) /* frame(): no LUMI_KEYS status; the task's loop ends */

/* Stock 0x080262FE..0x0802662E: one iteration over the ring. */
static int frame(lumi_consumer *c, const lumi_consumer_env *env)
{
    lumi_scan *scan = env->scan;
    uint32_t consumer, slot;
    unsigned int key;
    int status;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
    int taken = -1;
#endif

    if (!c->ready && load(&scan->startup) > 47) {
        if (!lumi_sensor_reference_update(scan->reference, c->reference))
            return LUMI_KEYS_UNSUPPORTED;
        c->ready = 1;
    }
    consumer = scan->consumer;
    if (consumer + 1 != scan->producer) {
        /* Stock's slot address wraps: 0x120 << 27 is 9 << 32. Other indices
         * give no slot's address. LUMI_FIX_T18: any index outside the ring,
         * one that wraps too, is put back into it, and this call decodes no
         * more frames: its count was that index's. */
        slot = consumer & 0x07FFFFFFu;
        if ((LUMI_FIX_T18 ? consumer : slot) >= LUMI_SCAN_RING) {
            if (!LUMI_FIX_T18)
                return LUMI_KEYS_UNSUPPORTED;
            scan->consumer = consumer & (LUMI_SCAN_RING - 1);
            return RESYNC;
        }
        if (!lumi_sensor_decode(&scan->ring[slot], c->reference, c->decoded))
            return LUMI_KEYS_INVALID;
        scan->consumer = (consumer + 1) & (LUMI_SCAN_RING - 1);
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
        taken = (int)slot;
#endif
    }
    for (key = 0; key < LUMI_SENSOR_KEYS; ++key)
        c->pairs[key] = env->sides[key] = c->decoded[key];
    if ((status = env->hooks->frame(env->hooks->context, c)) != LUMI_KEYS_OK)
        return status;
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
    lumi_diag_raw_frame(taken);
#endif
    if ((LUMI_FIX_D2 ? c->frames : lumi_wrap_i16(c->frames)) > 47)
        c->frames = 0;
    return LUMI_KEYS_OK;
}

/* Stock 0x08026C1E..0x08026CB2: toward full, half or a tenth, each divided by
 * the configured percentage, at most 1.
 */
static void brightness(lumi_consumer *c, const lumi_consumer_env *env)
{
    float scale = lumi_vfp_mul((float)lumi_config_table_value(&env->config->table, BRIGHTNESS), 0.01f);
    uint32_t activity = env->in->activity, tick = env->tick;
    float target, level;

    if (activity + 60000 < tick)
        target = lumi_vfp_div(0.1f, scale);
    else if (tick <= activity + 30000)
        target = lumi_vfp_div(1.0f, scale);
    else
        target = lumi_vfp_div(0.5f, scale);
    if (target > 1.0f)
        target = 1.0f;
    if (c->brightness > target) {
        level = lumi_vfp_sub(c->brightness, STEP);
        c->brightness = target > level ? target : level;
    }
    if (target > c->brightness) {
        level = lumi_vfp_add(c->brightness, STEP);
        c->brightness = target < level ? target : level;
    }
}

int lumi_consumer_task(lumi_consumer *consumer, const lumi_consumer_env *env)
{
    lumi_scan *scan;
    uint32_t difference, backlog, i;
    unsigned int key;
    int status;

    LUMI_REQUIRE(consumer != NULL && env != NULL && env->scan != NULL && env->topology != NULL &&
                     env->config != NULL && env->vm != NULL && env->in != NULL && env->keys != NULL &&
                     env->sides != NULL && env->hooks != NULL && env->hooks->frame != NULL &&
                     env->hooks->send != NULL,
                 LUMI_KEYS_INVALID);
    scan = env->scan;
    consumer->send = 0;
    consumer->packet.index = consumer->packet.bit = 0;
    if (env->vm->api != 0 && (status = report(consumer, env)) != LUMI_KEYS_OK)
        return status;

    /* Stock 0x080262E6..0x080262FA: unmasked, so any indices give a count. */
    difference = scan->producer - scan->consumer;
    backlog = difference - 1;
    if (backlog & 0x80000000u)
        backlog = difference + 3;
    LUMI_DIAG_SCHED_COUNT(backlog[backlog > 3 ? 3 : backlog]);
    for (i = 0; i != backlog; ++i) {
        LUMI_DIAG_DROP(LUMI_DIAG_ITERATIONS);
        LUMI_DIAG_SCHED_COUNT(iterations);
        if ((status = frame(consumer, env)) != LUMI_KEYS_OK) {
            if (LUMI_FIX_T18 && status == RESYNC) /* LUMI_FIX_T18: the count was the stray index's */
                break;
            return status;
        }
    }

    /* Stock 0x08026BF6..0x08026C1A; 0x08024638 sets the activity time. */
    ++consumer->frames;
    for (key = 0; key < LUMI_SENSOR_KEYS; ++key)
        if (env->keys->key[key].state == 2 || env->keys->key[key].state == 3) {
            env->in->activity = env->tick;
            break;
        }
    if (env->vm->power)
        env->in->activity = env->tick;
    brightness(consumer, env);

    /* Bytes past stock's buffer, or a checksum and F7 that would go there. */
    if (consumer->packet.index + (consumer->packet.bit > 0) + (consumer->send ? 2 : 0) > LUMI_PACKET_LARGE_SIZE)
        return LUMI_KEYS_UNSUPPORTED;
    if (!consumer->send)
        return LUMI_KEYS_OK;
    lumi_packet_large_finish(&consumer->packet);
    return env->hooks->send(env->hooks->context, consumer->packet.data,
                            lumi_packet_large_length(&consumer->packet));
}
