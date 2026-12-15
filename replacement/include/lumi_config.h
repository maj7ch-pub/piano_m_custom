/* Stock's config table and the chain that changes it: 107 entries of an id, a
 * range and a value, with a save and an active flag each; the setter that the
 * LittleFoot program and the host packets use, its follow-ups for the channel
 * ids and the MIDI mode, the channel announcement to the Nordic, and the
 * packets (lumi_packet.h) that report a change to the host and to the other
 * blocks of a cluster through lumi_midi_out's router.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md):
 * - Every table function looks its id up first. The lookup remembers the last
 *   id it found and that entry; ids from 256 on match nothing. An absent id
 *   reads as 0.
 * - A value outside the entry's range is not stored, but the setter's
 *   follow-ups still run: the change handler with that value, the broadcast and
 *   the notify with the value kept.
 * - When a change of id 0 or 1 leaves the low byte of 1 below that of 0, the
 *   other id is set to the same value.
 * - The announcement's bytes are not masked to 7 bits. For a MIDI mode above
 *   2 it leaves the first and last channel as they were.
 * - The broadcast skips ids 64..95.
 */
#ifndef LUMI_CONFIG_H
#define LUMI_CONFIG_H

#include "lumi_midi_out.h"
#include "lumi_topology.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CONFIG_ENTRIES 107
#define LUMI_CONFIG_BLOCK_IDS 256

typedef struct {
    uint8_t id;
    uint8_t save, active;
    int32_t min, max, value;
} lumi_config_entry;

typedef struct {
    lumi_config_entry entries[LUMI_CONFIG_ENTRIES]; /* in stock's order, not by id */
    uint8_t memo_id;    /* the last id found */
    int32_t memo_index; /* and its entry */
} lumi_config_table;

/* What stock reads of the cluster topology in a broadcast (stock 0x2000678C). */
typedef struct {
    int32_t blocks;                /* block count */
    const uint32_t *block_ids;     /* LUMI_CONFIG_BLOCK_IDS words: stock indexes them by
                                    * the block number's low byte */
    uint8_t records;               /* record count; record 0 is this block */
    const uint32_t *record_ids;    /* records words */
    const uint8_t *record_devices; /* records bytes */
} lumi_config_topology;

/* What stock reads on a change besides the table. */
typedef struct {
    lumi_midi_out *out;                  /* packets go to its router, the announcement to its Nordic queue */
    const lumi_midi_out_config *route;   /* what the router reads */
    uint8_t host;                        /* stock 0x2000443C: a host is connected */
    uint8_t device;                      /* stock 0x200102F4: this block's device index */
    uint32_t tick;                       /* stock 0x200102F8, ms */
    const lumi_config_topology *topology; /* NULL: no other blocks */
} lumi_config_env;

typedef struct {
    lumi_config_table table;
    /* Set by the announcement (stock 0x2000FA48..4B), zero-based. */
    uint8_t first, last; /* the channels notes use */
    uint8_t base;        /* the mode's base channel */
    uint8_t mpe;         /* MIDI mode 1 */
    /* The active entries are due to go to the host (stock app + 0x2BB0, 0x2BA8, 0x2BAC). */
    uint8_t sync;
    int32_t sync_index;
    uint32_t sync_due;
} lumi_config;

/* The table as after stock's reset; the rest 0. */
void lumi_config_init(lumi_config *config);

/* Stock's table functions. They check no pointer. */

/* The defaults over every entry, flags 0; the memo is entry 0. */
void lumi_config_table_reset(lumi_config_table *table);

/* 1 and the entry's index when present. A hit becomes the memo. */
int lumi_config_table_find(lumi_config_table *table, uint32_t id, int32_t *index);

int32_t lumi_config_table_value(lumi_config_table *table, uint32_t id);
int32_t lumi_config_table_max(lumi_config_table *table, uint32_t id);

/* Stored only when min <= value <= max. */
void lumi_config_table_set(lumi_config_table *table, uint32_t id, int32_t value);

/* The range from the lower to the higher of a and b; the value is clamped into it. */
void lumi_config_table_range(lumi_config_table *table, uint32_t id, int32_t a, int32_t b);

/* Both flags as given. */
void lumi_config_table_flags(lumi_config_table *table, uint32_t id, uint8_t active, uint8_t save);

/* 1 when the active flag is nonzero; 0 also for an absent id. */
int lumi_config_table_active(lumi_config_table *table, uint32_t id);

/* Both flags of every entry, without a lookup. */
void lumi_config_table_clear_flags(lumi_config_table *table);

/* With max(0) 15: ranges 1..16 for ids 0 and 1. With max(2) 1: range 0..2 for id 2. */
void lumi_config_repair(lumi_config_table *table);

/* The chain. Each returns LUMI_KEYS_OK, also when stock does nothing, and
 * LUMI_KEYS_INVALID with nothing changed for a NULL config, env, out or route.
 */

/* When value differs from the id's: set, the change handler, the broadcast,
 * then, with a host and the id active, the notify of the value now held.
 */
int lumi_config_set(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t value);

/* lumi_config_set() with the broadcast reading the cluster from source, where stock reads it:
 * the block count and ids, the record count and record 0's uid, and a block's device through
 * lumi_topology_find(). env's topology is not read. */
int lumi_config_set_cluster(lumi_config *config, const lumi_config_env *env, lumi_topology *source, uint32_t id,
                            int32_t value);

/* lumi_config_set_cluster() after its comparison, for a caller that has compared: config and
 * env as lumi_config_set() accepts them. */
void lumi_config_apply(lumi_config *config, const lumi_config_env *env, lumi_topology *source, uint32_t id,
                       int32_t value);

/* The change handler: the follow-ups of ids 0, 1, 2, 9 and 40. */
int lumi_config_changed(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t value);

/* Unless lo is already the min and hi the max: the range lo..hi, and with a
 * host, the id active and no sync pending, a sync due 100 ms on.
 */
int lumi_config_set_range(lumi_config *config, const lumi_config_env *env, uint32_t id, int32_t lo,
                          int32_t hi);

/* With id 2 active: the repair, then the flags of ids 0, 1, 9 and 40 for the
 * MIDI mode (saved, active as the mode uses them); with sync nonzero, a sync
 * due 100 ms after tick.
 */
int lumi_config_mode(lumi_config *config, int sync, uint32_t tick);

/* F0 00 21 10 78 3D 0D mode base count F7 to the Nordic queue, then the
 * channel bytes.
 */
int lumi_config_announce(lumi_config *config, const lumi_config_env *env);

/* A timed packet, time 0, of type 0x18: 0 (4 bits), id (8), value (32). */
int lumi_config_notify(const lumi_config_env *env, uint8_t device, uint32_t id, int32_t value);

/* For an active id outside 64..95 and more than one block: to every block
 * whose id is not this block's, a packet of type 0x10: 8 (4 bits), id (8),
 * value (32), with the device of the block's record, else 0.
 */
int lumi_config_broadcast(lumi_config *config, const lumi_config_env *env, uint32_t id);

#ifdef __cplusplus
}
#endif

#endif
