#include "lumi_config.h"
#include "lumi_config_shared.h"

#include "lumi_fix.h"
#include "lumi_pace.h"
#include "lumi_packet.h"

#include <stddef.h>

#define FULL(id, value) {id, -2147483647 - 1, 2147483647, value}

typedef struct {
    uint8_t id;
    int32_t min, max, value;
} config_default;

/* Stock 0x080300AC, in stock's order. */
static const config_default defaults[LUMI_CONFIG_ENTRIES] = {
    {0, 1, 16, 1},     {1, 1, 16, 16},    {2, 0, 2, 2},       {3, 0, 96, 48},
    {4, -10, 10, 0},   {5, -11, 11, 0},   {6, 0, 127, 74},    {7, 0, 2, 2},
    {8, -12, 12, 0},   {9, 1, 15, 15},    {40, 0, 1, 0},      {41, 1, 12, 1},
    {10, 0, 127, 64},  {11, 0, 127, 100}, {12, 0, 127, 127},  {13, 0, 127, 127},
    {14, 0, 127, 127}, {50, 1, 127, 1},   {51, 1, 127, 127},  {52, 0, 127, 0},
    {53, 0, 127, 127}, {54, 0, 127, 0},   {55, 0, 127, 127},  {15, 0, 1, 0},
    {16, 1, 127, 127}, {17, 0, 1, 0},     {18, 0, 127, 0},    {19, 0, 1, 0},
    {20, 0, 3, 0},     {21, 0, 127, 0},   {22, 0, 127, 0},    {23, 0, 127, 0},
    {24, 0, 127, 0},   {25, 0, 127, 0},   {26, 1, 500, 120},  {27, 0, 11, 0},
    {28, 0, 1, 0},     {33, 0, 1, 0},     FULL(34, -1002466), FULL(35, -3623796),
    {36, 0, 100, 100}, {30, 1, 4, 1},     {31, 1, 4, 1},      {32, 0, 5, 0},
    {56, 0, 1, 0},     {57, 0, 3, 0},     {58, 0, 1, 0},
    FULL(64, 0), FULL(65, 0), FULL(66, 0), FULL(67, 0), FULL(68, 0), FULL(69, 0), FULL(70, 0), FULL(71, 0),
    FULL(72, 0), FULL(73, 0), FULL(74, 0), FULL(75, 0), FULL(76, 0), FULL(77, 0), FULL(78, 0), FULL(79, 0),
    FULL(80, 0), FULL(81, 0), FULL(82, 0), FULL(83, 0), FULL(84, 0), FULL(85, 0), FULL(86, 0), FULL(87, 0),
    FULL(88, 0), FULL(89, 0), FULL(90, 0), FULL(91, 0), FULL(92, 0), FULL(93, 0), FULL(94, 0), FULL(95, 0),
    {100, 0, 4, 0},    {101, 0, 1, 1},    {102, 0, 1, 1},     {103, 0, 1, 1},
    {104, 0, 1, 1},    FULL(105, -1002466), FULL(106, -3623796), {107, 0, 4, 1},
    {108, 0, 1, 0},    {109, 0, 1, 0},    {110, 0, 1, 1},     {111, 0, 1, 1},
    FULL(112, -1002466), FULL(113, -3623796), {114, 0, 4, 2},  {115, 0, 1, 0},
    {116, 0, 1, 0},    {117, 0, 1, 0},    {118, 0, 1, 0},     FULL(119, -1002466),
    FULL(120, -3623796), {121, 0, 4, 3},  {122, 0, 1, 1},     {123, 0, 1, 1},
    {124, 0, 1, 0},    {125, 0, 1, 0},    FULL(126, -1002466), FULL(127, -3623796),
};

uint8_t lumi_config_defaults_byte(uint32_t offset)
{
    const config_default *d;
    uint32_t word;

    if (offset >= LUMI_CONFIG_TABLE_BYTES)
        return 0;
    d = &defaults[offset / 20];
    switch (offset % 20 / 4) {
    case 0: word = d->id; break;
    case 1: word = (uint32_t)d->min; break;
    case 2: word = (uint32_t)d->max; break;
    case 3: word = (uint32_t)d->value; break;
    default: word = 0; break;
    }
    return (uint8_t)(word >> (8 * (offset % 4)));
}

void lumi_config_defaults_image(uint8_t image[LUMI_CONFIG_TABLE_BYTES])
{
    uint32_t i;

    if (image == NULL)
        return;
    for (i = 0; i < LUMI_CONFIG_TABLE_BYTES; ++i)
        image[i] = lumi_config_defaults_byte(i);
}

void lumi_config_table_reset(lumi_config_table *table)
{
    unsigned int i;

    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i) {
        lumi_config_entry *entry = &table->entries[i];

        entry->id = defaults[i].id;
        entry->save = entry->active = 0;
        entry->min = defaults[i].min;
        entry->max = defaults[i].max;
        entry->value = defaults[i].value;
    }
    table->memo_index = 0;
    table->memo_id = table->entries[0].id;
}

/* Stock 0x08023590. */
__attribute__((noinline)) int lumi_config_table_find(lumi_config_table *table, uint32_t id, int32_t *index)
{
    int32_t i = 0;

    if (table->memo_id == id && (uint32_t)table->memo_index < LUMI_CONFIG_ENTRIES) {
        LUMI_PACE(cf_memo);
        *index = table->memo_index;
        return 1;
    }
    do {
        LUMI_PACE(cf_scan);
        if (table->entries[i].id == id) {
            LUMI_PACE(cf_found);
            table->memo_id = (uint8_t)id;
            table->memo_index = i;
            *index = i;
            return 1;
        }
    } while (++i != LUMI_CONFIG_ENTRIES);
    LUMI_PACE(cf_none);
    return 0;
}

/* Stock 0x080235CA, with its search (stock 0x08023590, lumi_config_table_find()) in line. */
__attribute__((noinline)) int32_t lumi_config_table_value(lumi_config_table *table, uint32_t id)
{
    const lumi_config_entry *entry = table->entries, *end = entry + LUMI_CONFIG_ENTRIES;

    if (table->memo_id == id && (uint32_t)table->memo_index < LUMI_CONFIG_ENTRIES) {
        LUMI_PACE(cv_memo);
        return table->entries[table->memo_index].value;
    }
#pragma clang loop unroll_count(4)
    for (; entry != end; ++entry) {
        LUMI_PACE(cv_scan);
        if (entry->id == id) {
            LUMI_PACE(cv_found);
            table->memo_id = (uint8_t)id;
            table->memo_index = entry - table->entries;
            return entry->value;
        }
    }
    LUMI_PACE(cv_none);
    return 0;
}

/* An in-line lookup for wrappers whose out-parameter stack traffic exceeds
 * stock's budget. The table and memo semantics are the public find's; each
 * wrapper has its own per-path cycle pads, including its search turns.
 */
#define TABLE_INDEX(prefix, absent)                                                                         \
    do {                                                                                                   \
        if (table->memo_id == id && (uint32_t)table->memo_index < LUMI_CONFIG_ENTRIES) {                       \
            LUMI_PACE(prefix##_lookup_memo);                                                                \
            index = table->memo_index;                                                                     \
        } else {                                                                                           \
            index = 0;                                                                                     \
            for (;;) {                                                                                     \
                LUMI_PACE(prefix##_lookup_scan);                                                            \
                if (table->entries[index].id == id) {                                                       \
                    LUMI_PACE(prefix##_lookup_found);                                                       \
                    table->memo_id = (uint8_t)id;                                                           \
                    table->memo_index = index;                                                              \
                    break;                                                                                 \
                }                                                                                          \
                if (++index == LUMI_CONFIG_ENTRIES) {                                                       \
                    LUMI_PACE(prefix##_none);                                                               \
                    absent;                                                                                \
                }                                                                                          \
            }                                                                                              \
        }                                                                                                  \
    } while (0)

/* Stock 0x0802461C. The shared lookup's out-parameter frame exceeds
 * the missing-id budget, so use the same defined-C lookup in this wrapper.
 */
__attribute__((noinline)) int32_t lumi_config_table_max(lumi_config_table *table, uint32_t id)
{
    int32_t index;

    TABLE_INDEX(cm, return 0);
    LUMI_PACE(cm_found);
    return table->entries[index].max;
}

/* Stock 0x0802618A. */
__attribute__((noinline)) void lumi_config_table_set(lumi_config_table *table, uint32_t id, int32_t value)
{
    lumi_config_entry *entry;
    int32_t index;

    TABLE_INDEX(cs, return);
    entry = &table->entries[index];
    if (entry->min > value) {
        LUMI_PACE(cs_low);
        return;
    }
    /* Stored or not, stock takes the same cycles: no branch. */
    if (value <= entry->max)
        entry->value = value;
    LUMI_PACE(cs_check);
}

/* Stock 0x080261B2. */
__attribute__((noinline)) void lumi_config_table_range(lumi_config_table *table, uint32_t id, int32_t a, int32_t b)
{
    lumi_config_entry *entry;
    int32_t index;

    TABLE_INDEX(cr, return);
    entry = &table->entries[index];
    if (a > b) {
        int32_t swap = a;

        a = b;
        b = swap;
    }
    entry->min = a;
    entry->max = b;
    if (entry->value < a) {
        LUMI_PACE(cr_low);
        entry->value = a;
        return;
    }
    if (entry->value > b)
        entry->value = b;
    LUMI_PACE(cr_check);
}

/* Stock 0x080261EE. */
__attribute__((noinline)) void lumi_config_table_flags(lumi_config_table *table, uint32_t id, uint8_t active,
                                                       uint8_t save)
{
    lumi_config_entry *entry;
    int32_t index;

    if (!lumi_config_table_find(table, id, &index)) {
        LUMI_PACE(cg_none);
        return;
    }
    entry = &table->entries[index];
    LUMI_PACE(cg_found);
    entry->save = save;
    entry->active = active;
}

/* Stock 0x0802620E. */
__attribute__((noinline)) int lumi_config_table_active(lumi_config_table *table, uint32_t id)
{
    lumi_config_entry *entry;
    int32_t index;
    int on;

    TABLE_INDEX(ca, return 0);
    entry = &table->entries[index];
    on = entry->active != 0;
    LUMI_PACE(ca_found);
    return on;
}

void lumi_config_table_clear_flags(lumi_config_table *table)
{
    unsigned int i;

    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        table->entries[i].save = table->entries[i].active = 0;
}

void lumi_config_repair(lumi_config_table *table)
{
    if (lumi_config_table_max(table, 0) == 15) {
        lumi_config_table_range(table, 0, 1, 16);
        lumi_config_table_range(table, 1, 1, 16);
    }
    if (lumi_config_table_max(table, 2) == 1)
        lumi_config_table_range(table, 2, 0, 2);
}

void lumi_config_init(lumi_config *config)
{
    lumi_config_table_reset(&config->table);
    config->first = config->last = config->base = config->mpe = 0;
    config->sync = 0;
    config->sync_index = 0;
    config->sync_due = 0;
}

static int ready(const lumi_config *config, const lumi_config_env *env)
{
    return config != NULL && env != NULL && env->out != NULL && env->route != NULL;
}

static void send(const lumi_config_env *env, lumi_packet *packet)
{
    (void)lumi_midi_out_route(env->out, env->route, packet->data, lumi_packet_length(packet));
}

/* Stock 0x0802BBC8; the sender at app + 0x2CF0 is the router. */
static void notify(const lumi_config_env *env, uint8_t device, uint32_t id, int32_t value)
{
    lumi_packet packet;
    uint32_t word = (uint32_t)value;

    /* The private packet always has room for these fixed fields. In payload
     * bit order: zero timestamp (32), tag 0x18 (7), zero selector (4), id (8),
     * and value (32). The resulting 83 bits occupy twelve 7-bit bytes.
     */
    lumi_packet_begin(&packet, (uint8_t)(device | 0x40));
    packet.data[6] = packet.data[7] = packet.data[8] = 0;
    packet.data[9] = packet.data[10] = 0;
    packet.data[11] = 3;
    packet.data[12] = (uint8_t)((id & 63u) << 1);
    /* The generic bit writer stores the entire final short byte, then ORs
     * the next field into it. Keep the extra id bits, including bit 7.
     */
    packet.data[13] = (uint8_t)((id >> 6) | ((word & 31u) << 2));
    packet.data[14] = (uint8_t)((word >> 5) & 127u);
    packet.data[15] = (uint8_t)((word >> 12) & 127u);
    packet.data[16] = (uint8_t)((word >> 19) & 127u);
    packet.data[17] = (uint8_t)(word >> 26);
    packet.data[18] = lumi_packet_checksum(packet.data + 6, 12);
    packet.data[19] = 0xF7;
    packet.index = 20;
    LUMI_PACE(cn_send);
    send(env, &packet);
}

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Where a broadcast reads the cluster: the topology itself, else the arrays. */
typedef struct {
    const lumi_config_topology *arrays;
    lumi_topology *source;
} cluster;

static int32_t blocks(const cluster *k)
{
    if (k->source != NULL)
        return (int32_t)load32(k->source->image + LUMI_TOPOLOGY_BLOCKS);
    return k->arrays->blocks;
}

static uint32_t block_id(const cluster *k, int32_t u)
{
    if (k->source != NULL)
        return load32(k->source->image + LUMI_TOPOLOGY_BLOCK_IDS + 4 * (u & 0xFF));
    return k->arrays->block_ids[u & 0xFF];
}

/* Record 0's id, 0 without records. */
static uint32_t own(const cluster *k)
{
    if (k->source != NULL)
        return lumi_topology_count(k->source) != 0 ?
            load32(k->source->image + LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_UID) : 0;
    return k->arrays->records != 0 ? k->arrays->record_ids[0] : 0;
}

/* Stock 0x0802B99C: the device byte of the record with this id. */
static uint8_t record_device(const cluster *k, uint32_t block)
{
    unsigned int i;

    if (k->source != NULL) {
        const uint8_t *record = lumi_topology_find(k->source, block);

        return record != NULL ? record[LUMI_TOPOLOGY_INDEX] : 0;
    }
    if (block == 0)
        return 0;
    for (i = 0; i < k->arrays->records; ++i)
        if (k->arrays->record_ids[i] == block)
            return k->arrays->record_devices[i];
    return 0;
}

/* Stock 0x0802BAE0. */
static inline __attribute__((always_inline)) void broadcast(lumi_config *config, const lumi_config_env *env, lumi_topology *source, uint32_t id)
{
    const cluster k = {env->topology, source};
    lumi_config_table *table = &config->table;
    int32_t n, u;

    if (!lumi_config_table_active(table, id) || id - 0x40u <= 0x1Fu)
        return;
    /* Fixed (LUMI_FIX_JOIN_OCTAVE): the topology octave is this block's own. */
    if (LUMI_FIX_JOIN_OCTAVE && id == 8)
        return;
    if ((source == NULL && env->topology == NULL) || (n = blocks(&k)) <= 1)
        return;
    /* P6: a cluster has 64 block ids. */
    if (LUMI_FIX_P6 && n > 64)
        n = 64;
    for (u = 0; u != n; ++u) {
        uint32_t block = block_id(&k, u);
        lumi_packet packet;
        uint8_t device;
        int32_t value;

        if (block == own(&k))
            continue;
        device = record_device(&k, block);
        value = lumi_config_table_value(table, id);
        lumi_packet_begin(&packet, device);
        if (lumi_packet_room(&packet, 51)) {
            lumi_packet_bits(&packet, 0x10, 7);
            lumi_packet_bits(&packet, 8, 4);
            lumi_packet_bits(&packet, id, 8);
            lumi_packet_bits(&packet, (uint32_t)value, 32);
        }
        lumi_packet_finish(&packet);
        send(env, &packet);
    }
}

/* Stock 0x0802A410. */
static void announce(lumi_config *config, const lumi_config_env *env)
{
    lumi_config_table *table = &config->table;
    uint8_t message[] = {0xF0, 0x00, 0x21, 0x10, 0x78, 0x3D, 0x0D, 0, 0, 0, 0xF7};
    uint8_t mode = (uint8_t)lumi_config_table_value(table, 2);
    uint8_t start = (uint8_t)lumi_config_table_value(table, 0);
    uint8_t base = (uint8_t)(start - 1);
    uint32_t end = (uint32_t)lumi_config_table_value(table, 1);
    uint8_t count;

    if (mode == 0) {
        count = (uint8_t)(end + 1u - start);
    } else if (mode == 1) {
        uint8_t upper = (uint8_t)lumi_config_table_value(table, 40);

        count = (uint8_t)lumi_config_table_value(table, 9);
        base = upper != 0 ? 15 : 0;
    } else if (mode == 2) {
        count = 1;
    } else {
        count = 15;
        base = 0;
    }
    /* P3: data bytes of a SysEx. */
    message[7] = LUMI_FIX_P3 ? mode & 0x7F : mode;
    message[8] = LUMI_FIX_P3 ? base & 0x7F : base;
    message[9] = LUMI_FIX_P3 ? count & 0x7F : count;
    (void)lumi_queue_push_sysex(env->out->nordic, message, sizeof message);

    config->base = base;
    config->mpe = mode == 1;
    if (mode == 0) {
        LUMI_PACE(can_range);
        config->first = base;
        config->last = (uint8_t)(base + count - 1);
    } else if (mode == 1 && base != 15) {
        LUMI_PACE(can_lower);
        config->first = (uint8_t)(base + 1);
        config->last = (uint8_t)(base + count);
    } else if (mode == 1) {
        LUMI_PACE(can_upper);
        config->first = (uint8_t)(15 - count);
        config->last = 14;
    } else if (mode == 2) {
        LUMI_PACE(can_single);
        config->first = config->last = base;
    } else {
        LUMI_PACE(can_other);
    }
}

/* Stock 0x0802A274. */
static inline __attribute__((always_inline)) void mode_change(lumi_config *config, int sync, uint32_t tick)
{
    lumi_config_table *table = &config->table;
    int32_t mode;

    if (!lumi_config_table_active(table, 2))
        return;
    lumi_config_repair(table);
    mode = lumi_config_table_value(table, 2);
    lumi_config_table_flags(table, 0, mode == 0 || mode == 2, 1);
    lumi_config_table_flags(table, 1, mode == 0, 1);
    lumi_config_table_flags(table, 9, mode == 1, 1);
    lumi_config_table_flags(table, 40, mode == 1, 1);
    if (sync) {
        config->sync = 1;
        config->sync_index = 0;
        config->sync_due = tick + 100;
    }
}

/* Stock 0x0802BC2C. Both values are read before either is compared. */
static inline __attribute__((always_inline)) void change(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t value)
{
    lumi_config_table *table = &config->table;

    if (id == 2) {
        uint8_t mode = (uint8_t)lumi_config_table_value(table, 2);
        uint8_t aftertouch = (uint8_t)lumi_config_table_value(table, 32);

        if (mode == 1 && aftertouch == 0) {
            LUMI_PACE(cc_aftertouch_set);
            lumi_config_table_set(table, 32, 1);
        } else {
            LUMI_PACE(cc_aftertouch_keep);
        }
        mode_change(config, 1, env->tick);
    } else if (id < 2) {
        uint8_t start = (uint8_t)lumi_config_table_value(table, 0);
        uint8_t end = (uint8_t)lumi_config_table_value(table, 1);
        uint32_t other = id ^ 1u;

        if (id == 0) {
            LUMI_PACE(cc_start);
        } else {
            LUMI_PACE(cc_end);
        }
        if (end < start) {
            LUMI_PACE(cc_cross);
            lumi_config_table_set(table, other, value);
            if (env->host && lumi_config_table_active(table, other))
                notify(env, env->device, other, lumi_config_table_value(table, other));
        }
        else {
            LUMI_PACE(cc_ordered);
        }
    } else if (id == 9) {
        LUMI_PACE(cc_members);
    } else if (id == 40) {
        LUMI_PACE(cc_zone);
    } else {
        LUMI_PACE(cc_plain);
        return;
    }
    announce(config, env);
}

int lumi_config_set(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t value)
{
    return lumi_config_set_cluster(config, env, NULL, id, value);
}

int lumi_config_set_cluster(lumi_config *config, const lumi_config_env *env, lumi_topology *source, uint32_t id,
                            int32_t value)
{
    if (!ready(config, env))
        return LUMI_KEYS_INVALID;
    if (lumi_config_table_value(&config->table, id) != value)
        lumi_config_apply(config, env, source, id, value);
    return LUMI_KEYS_OK;
}

void lumi_config_apply(lumi_config *config, const lumi_config_env *env, lumi_topology *source, uint32_t id,
                       int32_t value)
{
    lumi_config_table *table = &config->table;

    lumi_config_table_set(table, id, value);
    change(config, env, id, value);
    broadcast(config, env, source, id);
    if (env->host && lumi_config_table_active(table, id)) {
        LUMI_PACE(cc_notify);
        notify(env, env->device, id, lumi_config_table_value(table, id));
    } else {
        LUMI_PACE(cc_quiet);
    }
}

int lumi_config_changed(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t value)
{
    if (!ready(config, env))
        return LUMI_KEYS_INVALID;
    change(config, env, id, value);
    return LUMI_KEYS_OK;
}

/* Stock 0x08028E58. */
int lumi_config_set_range(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t lo,
                          int32_t hi)
{
    lumi_config_table *table;
    int32_t index, min = 0;

    if (!ready(config, env))
        return LUMI_KEYS_INVALID;
    table = &config->table;
    if (lumi_config_table_find(table, id, &index))
        min = table->entries[index].min;
    if (lo == min && lumi_config_table_max(table, id) == hi)
        return LUMI_KEYS_OK;
    lumi_config_table_range(table, id, lo, hi);
    if (env->host && lumi_config_table_active(table, id) && !config->sync) {
        config->sync_index = 0;
        config->sync = 1;
        config->sync_due = env->tick + 100;
    }
    return LUMI_KEYS_OK;
}

int lumi_config_mode(lumi_config *config, int sync, uint32_t tick)
{
    if (config == NULL)
        return LUMI_KEYS_INVALID;
    mode_change(config, sync, tick);
    return LUMI_KEYS_OK;
}

int lumi_config_announce(lumi_config *config, const lumi_config_env *env)
{
    if (!ready(config, env))
        return LUMI_KEYS_INVALID;
    announce(config, env);
    return LUMI_KEYS_OK;
}

int lumi_config_notify(const lumi_config_env *env, uint8_t device, uint32_t id, int32_t value)
{
    if (env == NULL || env->out == NULL || env->route == NULL)
        return LUMI_KEYS_INVALID;
    notify(env, device, id, value);
    return LUMI_KEYS_OK;
}

int lumi_config_broadcast(lumi_config *config, const lumi_config_env *env, uint32_t id)
{
    if (!ready(config, env))
        return LUMI_KEYS_INVALID;
    broadcast(config, env, NULL, id);
    return LUMI_KEYS_OK;
}
