/* Stock's cluster topology (0x2000678C): the blocks the Nordic reports in
 * topology messages (F0 00 21 10 75 30 ..), each a 0x98-byte record, and the
 * links between their ports, all in one byte image laid out as stock's.
 * Record 0 is this block.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md):
 * - A record is parsed into a scratch record and 0x97 of its 0x98 bytes are
 *   copied; the padding bytes +0x1B and +0x5D hold stack contents in stock and
 *   0 here.
 * - Reads run past the message's length, within the parser buffers.
 * - A name longer than 20 bytes misparses the rest of its record.
 * - A complete message zeroes only the uid of the record after the last one.
 *   Record index 63 is never staged.
 * - The link rebuild matches existing links without the near port, and the
 *   link list has no bound: link 252 overwrites the link count, links from 304
 *   on overwrite records.
 * - The cluster recompute (I19-I33) resets the cluster state before it tests
 *   whether clustering is on, compares port counts as signed bytes, finds
 *   neighbours by uid, and stores cluster numbers by the unmasked record index
 *   byte: past the 64 slots they land in the cluster fields, the block ids and
 *   records 0-2.
 *
 * Here LUMI_KEYS_UNSUPPORTED where stock writes or reads outside the image or
 * the message reads outside the readable bytes: a complete message of more
 * than 63 records and a record reaching past the readable bytes with nothing
 * changed; a link rebuild leaving the image after the records were replaced.
 */
#ifndef LUMI_TOPOLOGY_H
#define LUMI_TOPOLOGY_H

#include "lumi_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_TOPOLOGY_SIZE 0x5919u
#define LUMI_TOPOLOGY_RECORDS 63
#define LUMI_TOPOLOGY_RECORD_SIZE 0x98u
#define LUMI_TOPOLOGY_PORTS 16

/* Image offsets. */
#define LUMI_TOPOLOGY_CHANGED 0x0       /* u8: a record changed */
#define LUMI_TOPOLOGY_LINKS_CHANGED 0x1 /* u8: a uid, index, rotation or port changed */
#define LUMI_TOPOLOGY_NEXT 0x2          /* u8: the first index the next message must have */
/* The host report's next record, link, and record whose NAME and VERSION go
 * out (lumi_consumer.h); all four zero when it is done. */
#define LUMI_TOPOLOGY_SENT_RECORDS 0x3 /* u8 */
#define LUMI_TOPOLOGY_SENT_LINKS 0x4   /* u8 */
#define LUMI_TOPOLOGY_SENT_NAME 0x5    /* u8: sent as message type 6 */
#define LUMI_TOPOLOGY_SENT_VERSION 0x6 /* u8: sent as message type 7 */
#define LUMI_TOPOLOGY_LINKS 0x8         /* 12 bytes each: u32 uid A, u32 uid B, u8 port A, u8 port B */
#define LUMI_TOPOLOGY_LINK_SIZE 12u
#define LUMI_TOPOLOGY_LINK_COUNT 0xBD8  /* u16 */
#define LUMI_TOPOLOGY_OFFSET_X 0xBDC    /* s32: message byte 9 - 0x40 */
#define LUMI_TOPOLOGY_OFFSET_Y 0xBE0    /* s32: message byte 10 - 0x40 */
#define LUMI_TOPOLOGY_ACTIVE 0xBE8      /* u8: clustering active */
#define LUMI_TOPOLOGY_CLUSTER 0xBEC     /* u32 per index byte: its cluster number, 0 for none */
#define LUMI_TOPOLOGY_VISITED 0xCEC     /* u8 per record position, the recompute's */
#define LUMI_TOPOLOGY_NEXT_CLUSTER 0xD2C /* u32 */
#define LUMI_TOPOLOGY_WIDTH 0xD30       /* u32: record 0's cluster */
#define LUMI_TOPOLOGY_HEIGHT 0xD34      /* u32 */
#define LUMI_TOPOLOGY_X 0xD38           /* u32: record 0's place in it */
#define LUMI_TOPOLOGY_Y 0xD3C           /* u32 */
#define LUMI_TOPOLOGY_CLUSTER_MASTER 0xD40 /* u8 */
#define LUMI_TOPOLOGY_BLOCKS 0xD44      /* stock 0x200074D0, the block count */
#define LUMI_TOPOLOGY_BLOCK_IDS 0xD48   /* u32 per block of the cluster */
#define LUMI_TOPOLOGY_RECORD 0xE48      /* records 0..62 */
#define LUMI_TOPOLOGY_STAGING 0x33B0    /* 63 records being received */
#define LUMI_TOPOLOGY_COUNT 0x5918      /* u8: records */

/* Record offsets. */
#define LUMI_TOPOLOGY_SERIAL 0x0      /* 16 bytes */
#define LUMI_TOPOLOGY_UID 0x10        /* u32 */
#define LUMI_TOPOLOGY_INDEX 0x14      /* u8: matched against a port number - 1 */
#define LUMI_TOPOLOGY_FLAGS 0x17      /* u8 each for flag bits 0..3 */
#define LUMI_TOPOLOGY_MASTER 0x18     /* flag bit 1 */
#define LUMI_TOPOLOGY_USB 0x19        /* flag bit 2: record 0's selects the USB cluster word */
#define LUMI_TOPOLOGY_PORT 0x1C       /* u32 uid per port */
#define LUMI_TOPOLOGY_PORT_COUNT 0x5C /* u8 */
#define LUMI_TOPOLOGY_ROTATION 0x5E   /* u16, degrees */
#define LUMI_TOPOLOGY_NAME 0x60       /* 21 bytes */
#define LUMI_TOPOLOGY_VERSION 0x75    /* 33 bytes */
#define LUMI_TOPOLOGY_RANGE 0x96      /* u8: channel range, first | last << 4 */

typedef struct {
    uint8_t image[LUMI_TOPOLOGY_SIZE];
} lumi_topology;

/* Stock's boot image. */
void lumi_topology_init(lumi_topology *topology);

/* The topology functions check no pointer. */

uint8_t lumi_topology_count(const lumi_topology *topology);

/* Record i (below LUMI_TOPOLOGY_RECORDS) of the live records. */
uint8_t *lumi_topology_record(lumi_topology *topology, unsigned int i);

/* Stock 0x0802E734: all zero but +0x16 0x10 and the range 0xF1; +0x1B, +0x5D
 * and +0x97 untouched.
 */
void lumi_topology_record_defaults(uint8_t *record);

/* Stock 0x08026230: 16 nonzero serial bytes starting with one of the nine
 * product prefixes, and a nonzero uid.
 */
int lumi_topology_valid(const uint8_t *record);

/* Stock 0x08026E18: a valid record of the count has this index. */
int lumi_topology_present(lumi_topology *topology, uint8_t index);

/* Stock 0x08026E50: the first record of the count with this uid; NULL for uid 0. */
uint8_t *lumi_topology_find(lumi_topology *topology, uint32_t uid);

/* Stock 0x08026F4C: record 0's master flag, 0 without records. */
uint8_t lumi_topology_master(const lumi_topology *topology);

/* Stock 0x0802BDA0, the cluster recompute: numbers the blocks' clusters from
 * their port links (2 x 2 squares grown into rectangles, then rows, then
 * columns) and sets record 0's cluster size, place, master flag, block count
 * and block ids. Cluster numbers are indexed by the record index byte without
 * bound, as stock's; those words land inside the image and are kept.
 * LUMI_KEYS_UNSUPPORTED, before any change, when clustering is active and more
 * than 126 records make stock read past the image.
 */
int lumi_topology_recompute(lumi_topology *topology);

/* The topology branch of stock's SysEx handler (0x080271AC from 0x08027500),
 * with the cluster recompute after each link rebuild. message: length bytes,
 * readable bytes from it may be read. changed: 1 when the message completed
 * the topology and a record or the count changed, else 0. LUMI_KEYS_OK, or
 * LUMI_KEYS_UNSUPPORTED (above).
 */
int lumi_topology_message(lumi_topology *topology, const uint8_t *message, uint16_t length, uint32_t readable,
                          int *changed);

#ifdef __cplusplus
}
#endif

#endif
