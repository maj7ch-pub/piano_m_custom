#include "lumi_topology.h"

#include "lumi_fix.h"

#include <stddef.h>
#include <stdint.h>

#define PREFIXES 9
#define FIRST_RECORD_BYTE 0xB
#define STAGED_SIZE 0x97u
/* The links that end before the link count, and the cluster words. */
#define LINKS ((LUMI_TOPOLOGY_LINK_COUNT - LUMI_TOPOLOGY_LINKS) / LUMI_TOPOLOGY_LINK_SIZE)
#define CLUSTERS 64

/* The recompute's families (stock 0x08026E88). */
#define LIGHTPAD 1
#define SEABOARD 6
#define KEYBOARD 8

/* Records whose bytes the recompute reads lie inside the image. */
#define INSIDE_RECORDS 126

static const char prefixes[PREFIXES][3] = {
    {'L', 'I', 'C'}, {'L', 'O', 'C'}, {'D', 'C', 'B'}, {'T', 'C', 'B'}, {'L', 'P', 'B'},
    {'L', 'P', 'M'}, {'S', 'B', 'B'}, {'L', 'P', 'X'}, {'L', 'K', 'B'},
};

static const uint8_t families[PREFIXES] = {2, 3, 4, 5, LIGHTPAD, LIGHTPAD, SEABOARD, 7, KEYBOARD};

/* Stock's boot image holds 1 at these offsets, cluster state the recompute keeps. */
static const uint16_t boot_ones[] = {LUMI_TOPOLOGY_ACTIVE, LUMI_TOPOLOGY_NEXT_CLUSTER, LUMI_TOPOLOGY_WIDTH,
                                     LUMI_TOPOLOGY_HEIGHT, LUMI_TOPOLOGY_BLOCKS};

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t load16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void store16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static int same(const uint8_t *a, const uint8_t *b, unsigned int length)
{
    unsigned int i;

    for (i = 0; i < length; ++i)
        if (a[i] != b[i])
            return 0;
    return 1;
}

typedef uint32_t __attribute__((may_alias)) word32;

/* n bytes from p set to 0: the head up to a word boundary, the words, the tail. */
static void zero(uint8_t *p, unsigned int n)
{
    for (; n != 0 && ((uintptr_t)p & 3u) != 0; --n)
        *p++ = 0;
    for (; n >= 4; n -= 4, p += 4)
        *(word32 *)p = 0;
    for (; n != 0; --n)
        *p++ = 0;
}

typedef uint32_t __attribute__((may_alias, aligned(1))) word32_at;

/* count words from p set to 0, eight at a time (count a multiple of 8). */
static inline __attribute__((always_inline)) void zero_words(uint8_t *p, unsigned int count)
{
    word32_at *w = (word32_at *)p, *end = w + count;

    for (; w != end; w += 8) {
        w[0] = 0;
        w[1] = 0;
        w[2] = 0;
        w[3] = 0;
        w[4] = 0;
        w[5] = 0;
        w[6] = 0;
        w[7] = 0;
    }
}

void lumi_topology_record_defaults(uint8_t *record)
{
    zero(record, 0x1B);
    record[0x16] = 0x10;
    zero(record + LUMI_TOPOLOGY_PORT, LUMI_TOPOLOGY_PORT_COUNT - LUMI_TOPOLOGY_PORT + 1);
    zero(record + LUMI_TOPOLOGY_ROTATION, LUMI_TOPOLOGY_RANGE - LUMI_TOPOLOGY_ROTATION);
    record[LUMI_TOPOLOGY_RANGE] = 0xF1;
}

/* The image is all zero here and the boot ones lie before the records, so a record's
 * defaults are its two non-zero bytes. */
static void record_defaults_zeroed(uint8_t *record)
{
    record[0x16] = 0x10;
    record[LUMI_TOPOLOGY_RANGE] = 0xF1;
}

void lumi_topology_init(lumi_topology *topology)
{
    unsigned int i;

    zero(topology->image, LUMI_TOPOLOGY_SIZE);
    for (i = 0; i < sizeof boot_ones / sizeof boot_ones[0]; ++i)
        topology->image[boot_ones[i]] = 1;
    for (i = 0; i < LUMI_TOPOLOGY_RECORDS; ++i) {
        record_defaults_zeroed(lumi_topology_record(topology, i));
        record_defaults_zeroed(topology->image + LUMI_TOPOLOGY_STAGING + LUMI_TOPOLOGY_RECORD_SIZE * i);
    }
}

uint8_t lumi_topology_count(const lumi_topology *topology)
{
    return topology->image[LUMI_TOPOLOGY_COUNT];
}

uint8_t *lumi_topology_record(lumi_topology *topology, unsigned int i)
{
    return topology->image + LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_RECORD_SIZE * i;
}

int lumi_topology_valid(const uint8_t *record)
{
    unsigned int i;

    for (i = 0; i < 16; ++i)
        if (record[LUMI_TOPOLOGY_SERIAL + i] == 0)
            return 0;
    for (i = 0; i < PREFIXES; ++i)
        if (record[0] == (uint8_t)prefixes[i][0] && record[1] == (uint8_t)prefixes[i][1] &&
            record[2] == (uint8_t)prefixes[i][2])
            break;
    if (i == PREFIXES)
        return 0;
    return load32(record + LUMI_TOPOLOGY_UID) != 0;
}

int lumi_topology_present(lumi_topology *topology, uint8_t index)
{
    uint8_t *record;
    unsigned int i;

    for (i = 0; i < lumi_topology_count(topology); ++i) {
        record = lumi_topology_record(topology, i);
        if (record[LUMI_TOPOLOGY_INDEX] == index && lumi_topology_valid(record))
            return 1;
    }
    return 0;
}

uint8_t *lumi_topology_find(lumi_topology *topology, uint32_t uid)
{
    unsigned int i;

    if (uid == 0)
        return NULL;
    for (i = 0; i < lumi_topology_count(topology); ++i)
        if (load32(lumi_topology_record(topology, i) + LUMI_TOPOLOGY_UID) == uid)
            return lumi_topology_record(topology, i);
    return NULL;
}

uint8_t lumi_topology_master(const lumi_topology *topology)
{
    if (lumi_topology_count(topology) == 0)
        return 0;
    return topology->image[LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_MASTER];
}

/* The message's bytes; inside drops to 0 at the first read outside the
 * readable ones, which reads as 0.
 */
typedef struct {
    const uint8_t *message;
    uint32_t readable;
    int inside;
} reader;

static uint8_t at(reader *r, uint32_t i)
{
    if (i >= r->readable) {
        r->inside = 0;
        return 0;
    }
    return r->message[i];
}

static uint32_t uid_at(reader *r, uint32_t o)
{
    uint32_t uid = (uint32_t)at(r, o) << 21;

    uid += (uint32_t)at(r, o + 1) << 14;
    uid += (uint32_t)at(r, o + 2) << 7;
    return uid + at(r, o + 3);
}

/* The record at offset o into record; returns the offset after it. */
static uint32_t parse_record(reader *r, uint32_t o, uint8_t *record)
{
    uint32_t i, length, ports;
    uint8_t flags, slot;
    int8_t serial;

    lumi_topology_record_defaults(record);
    store32(record + LUMI_TOPOLOGY_UID, uid_at(r, o));
    record[LUMI_TOPOLOGY_INDEX] = at(r, o + 4);
    record[0x15] = at(r, o + 5);
    flags = at(r, o + 6);
    for (i = 0; i < 4; ++i)
        record[LUMI_TOPOLOGY_FLAGS + i] = (uint8_t)(flags >> i & 1);
    record[0x16] = at(r, o + 7);
    store16(record + LUMI_TOPOLOGY_ROTATION, (uint16_t)((at(r, o + 8) & 3) * 90));
    record[LUMI_TOPOLOGY_RANGE] = (uint8_t)(at(r, o + 10) | at(r, o + 9) << 4);
    for (i = 0; i < 16; ++i) {
        serial = (int8_t)at(r, o + 11 + i);
        record[LUMI_TOPOLOGY_SERIAL + i] = serial < 0 ? 0 : (uint8_t)serial;
    }
    /* The version length follows the bytes taken, not the name's length. */
    length = at(r, o + 27);
    o += 28;
    if (length > 20)
        length = 20;
    for (i = 0; i < length; ++i)
        record[LUMI_TOPOLOGY_NAME + i] = at(r, o + i);
    o += length;
    length = at(r, o++);
    if (length > 33)
        length = 33;
    for (i = 0; i < length; ++i)
        record[LUMI_TOPOLOGY_VERSION + i] = at(r, o + i);
    o += length;
    ports = at(r, o++);
    record[LUMI_TOPOLOGY_PORT_COUNT] = (uint8_t)ports;
    for (i = 0; i < ports; ++i, o += 5) {
        slot = at(r, o);
        if (slot < LUMI_TOPOLOGY_PORTS)
            store32(record + LUMI_TOPOLOGY_PORT + 4 * slot, uid_at(r, o + 1));
    }
    return o;
}

/* The record compared with the live one at index, then staged. */
static void stage(lumi_topology *topology, const uint8_t *record, uint32_t index)
{
    uint8_t *image = topology->image, *live = lumi_topology_record(topology, index);
    uint8_t *staged = image + LUMI_TOPOLOGY_STAGING + LUMI_TOPOLOGY_RECORD_SIZE * index;
    int uid = load32(record + LUMI_TOPOLOGY_UID) != load32(live + LUMI_TOPOLOGY_UID);
    int position = record[LUMI_TOPOLOGY_INDEX] != live[LUMI_TOPOLOGY_INDEX];
    int ports = !same(record + LUMI_TOPOLOGY_PORT, live + LUMI_TOPOLOGY_PORT, 4 * LUMI_TOPOLOGY_PORTS);
    unsigned int i;

    if (uid || position || record[0x17] != live[0x17] || !same(record + 0x18, live + 0x18, 3) ||
        !same(record + LUMI_TOPOLOGY_SERIAL, live + LUMI_TOPOLOGY_SERIAL, 16) ||
        !same(record + LUMI_TOPOLOGY_VERSION, live + LUMI_TOPOLOGY_VERSION, 33) ||
        !same(record + LUMI_TOPOLOGY_NAME, live + LUMI_TOPOLOGY_NAME, 21) || ports)
        image[LUMI_TOPOLOGY_CHANGED] |= 1;
    if (uid || position ||
        load16(record + LUMI_TOPOLOGY_ROTATION) != load16(live + LUMI_TOPOLOGY_ROTATION) || ports)
        image[LUMI_TOPOLOGY_LINKS_CHANGED] |= 1;
    for (i = 0; i < STAGED_SIZE; ++i)
        staged[i] = record[i];
}

/* Whether link k's bytes up to its ports lie inside the image. */
static int link_inside(uint32_t k)
{
    return LUMI_TOPOLOGY_LINKS + LUMI_TOPOLOGY_LINK_SIZE * k + 10 <= LUMI_TOPOLOGY_SIZE;
}

static uint8_t *link_at(lumi_topology *topology, uint32_t k)
{
    return topology->image + LUMI_TOPOLOGY_LINKS + LUMI_TOPOLOGY_LINK_SIZE * k;
}

/* Stock's first scan: a link between the two with the far port, either way
 * round; the near port is not compared. -1 at a link outside the image.
 */
static int linked(lumi_topology *topology, uint32_t n, uint32_t self, uint32_t other, uint8_t port)
{
    uint8_t *link;
    uint32_t k;

    for (k = 0; k < n; ++k) {
        if (!link_inside(k))
            return -1;
        link = link_at(topology, k);
        if ((load32(link) == self && load32(link + 4) == other && link[9] == port) ||
            (load32(link + 4) == self && load32(link) == other && link[8] == port))
            return 1;
    }
    return 0;
}

/* The second scan: this exact link. -1 at a link outside the image. */
static int listed(lumi_topology *topology, uint32_t n, uint32_t a, uint32_t b, uint8_t port_a, uint8_t port_b)
{
    uint8_t *link;
    uint32_t k;

    for (k = 0; k < n; ++k) {
        if (!link_inside(k))
            return -1;
        link = link_at(topology, k);
        if (load32(link) == a && link[8] == port_a && load32(link + 4) == b && link[9] == port_b)
            return 1;
    }
    return 0;
}

/* The links from the ports two valid records name each other on. The record
 * count is read once; the link count, uids and ports as they are used.
 */
static int rebuild(lumi_topology *topology)
{
    uint8_t *image = topology->image, *record, *other, *link, port_a, port_b;
    uint32_t n, k, self, far, a, b;
    unsigned int i, p, count;
    int j, found;

    n = load16(image + LUMI_TOPOLOGY_LINK_COUNT);
    if (LUMI_FIX_I18 && n > LINKS)
        n = LINKS;
    for (k = 0; k < n; ++k) {
        if (!link_inside(k))
            return LUMI_KEYS_UNSUPPORTED;
        link = link_at(topology, k);
        store32(link, 0);
        store32(link + 4, 0);
        link[8] = link[9] = 0x10;
    }
    store16(image + LUMI_TOPOLOGY_LINK_COUNT, 0);
    count = lumi_topology_count(topology);
    if (count == 1)
        return lumi_topology_recompute(topology);
    for (i = 0; i < count; ++i) {
        record = lumi_topology_record(topology, i);
        if (!lumi_topology_valid(record))
            continue;
        for (p = 0; p < LUMI_TOPOLOGY_PORTS; ++p) {
            other = lumi_topology_find(topology, load32(record + LUMI_TOPOLOGY_PORT + 4 * p));
            if (other == NULL || !lumi_topology_valid(other))
                continue;
            n = load16(image + LUMI_TOPOLOGY_LINK_COUNT);
            self = load32(record + LUMI_TOPOLOGY_UID);
            for (j = LUMI_TOPOLOGY_PORTS - 1; j >= 0; --j) {
                if (load32(other + LUMI_TOPOLOGY_PORT + 4 * j) != self)
                    continue;
                far = load32(other + LUMI_TOPOLOGY_UID);
                found = linked(topology, n, self, far, (uint8_t)j);
                if (found < 0)
                    return LUMI_KEYS_UNSUPPORTED;
                if (found)
                    continue;
                if (self < far) {
                    a = self;
                    b = far;
                    port_a = (uint8_t)p;
                    port_b = (uint8_t)j;
                } else {
                    a = far;
                    b = self;
                    port_a = (uint8_t)j;
                    port_b = (uint8_t)p;
                }
                found = listed(topology, n, a, b, port_a, port_b);
                if (found < 0)
                    return LUMI_KEYS_UNSUPPORTED;
                if (found)
                    break;
                /* I18: a link the list has no room for is left out. */
                if (LUMI_FIX_I18 && n >= LINKS)
                    break;
                if (!link_inside(n))
                    return LUMI_KEYS_UNSUPPORTED;
                /* The count first: link 252's uid A lands on it. */
                store16(image + LUMI_TOPOLOGY_LINK_COUNT, (uint16_t)(n + 1));
                link = link_at(topology, n);
                store32(link, a);
                store32(link + 4, b);
                link[8] = port_a;
                link[9] = port_b;
                break;
            }
        }
    }
    return lumi_topology_recompute(topology);
}

/* One pass over the message. Without apply only the reads are made, as far as
 * stock's path goes, and LUMI_KEYS_UNSUPPORTED reports one outside the
 * readable bytes or a complete topology of more than 63 records.
 */
static int message_pass(lumi_topology *topology, reader *r, uint16_t length, int apply, int *changed)
{
    uint8_t *image = topology->image, record[LUMI_TOPOLOGY_RECORD_SIZE] = {0};
    uint8_t check, first, next, here, total, old, k;
    int8_t x, y;
    int32_t i, end = (int32_t)length - 2;
    uint32_t o;

    check = (uint8_t)end;
    for (i = 0; i < end; ++i)
        check = (uint8_t)((check << 1 | check >> 7) ^ at(r, (uint32_t)i));
    if (at(r, (uint32_t)end) != (check & 0x7F))
        goto done;
    here = at(r, 8);
    first = at(r, 6);
    total = at(r, 7);
    x = (int8_t)at(r, 9);
    y = (int8_t)at(r, 10);
    if (apply) {
        store32(image + LUMI_TOPOLOGY_OFFSET_X, (uint32_t)(x - 0x40));
        store32(image + LUMI_TOPOLOGY_OFFSET_Y, (uint32_t)(y - 0x40));
    }
    if (first == 0) {
        if (apply)
            image[LUMI_TOPOLOGY_CHANGED] = image[LUMI_TOPOLOGY_LINKS_CHANGED] = image[LUMI_TOPOLOGY_NEXT] = 0;
        next = 0;
    } else if (image[LUMI_TOPOLOGY_NEXT] != first) {
        goto done;
    } else {
        next = first;
    }
    o = FIRST_RECORD_BYTE;
    for (k = 0; k < here && end > (int32_t)o && r->inside; ++k) {
        o = parse_record(r, o, record);
        if (apply && (uint32_t)k + first <= LUMI_TOPOLOGY_RECORDS - 1)
            stage(topology, record, (uint32_t)k + first);
    }
    /* I17: fewer records than the message claims, or a record with no slot;
     * I18: a topology of more records than there are slots. Refused in the
     * first pass, with nothing changed.
     */
    if (!apply && ((LUMI_FIX_I17 && (k != here || (uint32_t)first + here > LUMI_TOPOLOGY_RECORDS)) ||
                   (LUMI_FIX_I18 && total > LUMI_TOPOLOGY_RECORDS)))
        return LUMI_KEYS_UNSUPPORTED;
    next = (uint8_t)(next + here);
    if (apply)
        image[LUMI_TOPOLOGY_NEXT] = next;
    if (next != total)
        goto done;
    if (!apply)
        return !r->inside || total > LUMI_TOPOLOGY_RECORDS ? LUMI_KEYS_UNSUPPORTED : LUMI_KEYS_OK;
    old = image[LUMI_TOPOLOGY_COUNT];
    image[LUMI_TOPOLOGY_COUNT] = total;
    for (i = total; i < LUMI_TOPOLOGY_RECORDS; ++i)
        store32(lumi_topology_record(topology, (unsigned int)i) + LUMI_TOPOLOGY_UID, 0);
    for (o = 0; o < LUMI_TOPOLOGY_RECORD_SIZE * total; ++o)
        image[LUMI_TOPOLOGY_RECORD + o] = image[LUMI_TOPOLOGY_STAGING + o];
    if (image[LUMI_TOPOLOGY_LINKS_CHANGED] || image[LUMI_TOPOLOGY_COUNT] != old)
        if (rebuild(topology) != LUMI_KEYS_OK)
            return LUMI_KEYS_UNSUPPORTED;
    *changed = image[LUMI_TOPOLOGY_CHANGED] || image[LUMI_TOPOLOGY_COUNT] != old;
done:
    return r->inside ? LUMI_KEYS_OK : LUMI_KEYS_UNSUPPORTED;
}

int lumi_topology_message(lumi_topology *topology, const uint8_t *message, uint16_t length, uint32_t readable,
                          int *changed)
{
    reader r;
    int result;

    *changed = 0;
    r.message = message;
    /* I17: no read past the message's length. */
    r.readable = LUMI_FIX_I17 && readable > length ? length : readable;
    r.inside = 1;
    result = message_pass(topology, &r, length, 0, changed);
    /* I17, I18: a message the first pass refuses is ignored. */
    if (result != LUMI_KEYS_OK)
        return LUMI_FIX_I17 || LUMI_FIX_I18 ? LUMI_KEYS_OK : result;
    return message_pass(topology, &r, length, 1, changed);
}

/* Stock 0x08026E88: the family of the record with this uid, 0 for none. */
static uint8_t family(lumi_topology *topology, uint32_t uid)
{
    const uint8_t *record = lumi_topology_find(topology, uid);
    unsigned int i;

    if (record == NULL)
        return 0;
    for (i = 0; i < PREFIXES; ++i)
        if (record[0] == (uint8_t)prefixes[i][0] && record[1] == (uint8_t)prefixes[i][1] &&
            record[2] == (uint8_t)prefixes[i][2])
            return families[i];
    return 0;
}

static uint32_t port(const uint8_t *record, unsigned int i)
{
    return load32(record + LUMI_TOPOLOGY_PORT + 4 * i);
}

/* The cluster word of the record's index byte, without bound. */
static uint8_t *cluster_word(lumi_topology *topology, const uint8_t *record)
{
    return topology->image + LUMI_TOPOLOGY_CLUSTER + 4 * record[LUMI_TOPOLOGY_INDEX];
}

/* I31: an index byte past the cluster words has no cluster and gets none. */
static uint32_t cluster_of(lumi_topology *topology, const uint8_t *record)
{
    if (LUMI_FIX_I31 && record[LUMI_TOPOLOGY_INDEX] >= CLUSTERS)
        return 0;
    return load32(cluster_word(topology, record));
}

static void number(lumi_topology *topology, const uint8_t *record, uint32_t cl)
{
    if (LUMI_FIX_I31 && record[LUMI_TOPOLOGY_INDEX] >= CLUSTERS)
        return;
    store32(cluster_word(topology, record), cl);
}

/* Stock 0x080296B8: the block's neighbour on side 0..3, of its family and in
 * cluster cl (0: none yet), or NULL. Lightpads use the port pair the rotation
 * gives and check that the neighbour names this block on a port of the other
 * parity unless both ports agree; Seaboard and keyboard blocks have sides 0
 * and 2 only.
 */
static uint8_t *beside(lumi_topology *topology, const uint8_t *block, unsigned int side, uint32_t cl)
{
    uint8_t *other;
    uint32_t self, a, b, uid;
    uint16_t rotation;
    uint8_t kind, s;
    unsigned int j;
    int check, found;

    if (block == NULL)
        return NULL;
    self = load32(block + LUMI_TOPOLOGY_UID);
    kind = family(topology, self);
    if (kind == LIGHTPAD) {
        rotation = load16(block + LUMI_TOPOLOGY_ROTATION);
        if (rotation % 90 != 0 || rotation > 270)
            return NULL;
        s = (uint8_t)(6 - 2 * (rotation / 90) + 2 * side);
        if (s > 7)
            s = (uint8_t)(s - 8);
    } else if (kind == SEABOARD || kind == KEYBOARD) {
        if (side != 0 && side != 2)
            return NULL;
        s = side == 0 ? 0 : kind == SEABOARD ? 3 : 6;
    } else {
        return NULL;
    }
    a = port(block, s);
    check = 0;
    if (kind == SEABOARD) {
        uid = a;
    } else {
        b = port(block, (uint8_t)(s + 1));
        if (a == 0) {
            s = (uint8_t)(s + 1);
            uid = b;
            check = 1;
        } else {
            uid = a;
            check = a != b;
        }
    }
    /* No record: stock's check reads the boot alias, and the family is 0. */
    other = lumi_topology_find(topology, uid);
    if (other == NULL)
        return NULL;
    if (check) {
        found = 0;
        for (j = 0; j < LUMI_TOPOLOGY_PORTS; ++j)
            if (port(other, j) == self && ((s + j) & 1) != 0)
                found = 1;
        if (!found)
            return NULL;
    }
    if (family(topology, uid) != kind)
        return NULL;
    return cluster_of(topology, other) == cl ? other : NULL;
}

/* At most count + 1 steps along side through cluster cl. */
static uint8_t *walk(lumi_topology *topology, uint8_t *block, unsigned int side, uint32_t cl)
{
    uint32_t count = lumi_topology_count(topology), steps;
    uint8_t *next;

    for (steps = 0; (next = beside(topology, block, side, cl)) != NULL && steps <= count; ++steps)
        block = next;
    return block;
}

/* Stock 0x08029894: the end on side 0, then on side 3, through the block's cluster. */
static uint8_t *origin(lumi_topology *topology, uint8_t *block)
{
    uint32_t cl = cluster_of(topology, block);

    return walk(topology, walk(topology, block, 0, cl), 3, cl);
}

/* Stock 0x0802982C (side 2) and 0x08029860 (side 1): the blocks in the line
 * from block through its cluster, at most count + 1.
 */
static uint32_t extent(lumi_topology *topology, uint8_t *block, unsigned int side)
{
    uint32_t cl = cluster_of(topology, block), count = lumi_topology_count(topology), n = 1;

    while ((block = beside(topology, block, side, cl)) != NULL && n <= count)
        ++n;
    return n;
}

/* Stock 0x08028490: from position i on, the unnumbered, unvisited record with
 * the most ports (the count as a signed byte), then the lowest index byte,
 * then the first; record i when there is none. Marks it visited.
 */
static uint8_t *pick(lumi_topology *topology, uint32_t i)
{
    uint8_t *image = topology->image, *best = lumi_topology_record(topology, i), *record;
    uint8_t position = (uint8_t)i, index = 0xFF;
    int32_t ports = -1;
    uint32_t j, count = lumi_topology_count(topology);

    for (j = i; j < count; ++j) {
        record = lumi_topology_record(topology, j);
        if (cluster_of(topology, record) != 0 || image[LUMI_TOPOLOGY_VISITED + j] != 0)
            continue;
        if (record[LUMI_TOPOLOGY_PORT_COUNT] > ports ||
            (record[LUMI_TOPOLOGY_PORT_COUNT] == ports && record[LUMI_TOPOLOGY_INDEX] < index)) {
            ports = LUMI_FIX_I22 ? record[LUMI_TOPOLOGY_PORT_COUNT] : (int8_t)record[LUMI_TOPOLOGY_PORT_COUNT];
            position = (uint8_t)j;
            best = record;
            index = record[LUMI_TOPOLOGY_INDEX];
        }
    }
    image[LUMI_TOPOLOGY_VISITED + position] = 1;
    return best;
}

/* One step of a seed's growth: the unnumbered neighbour on side out of edge,
 * span - 1 blocks on along side up, then span blocks back along the opposite
 * side numbered cl. 0 when there is no neighbour or the line is short.
 */
static int grow(lumi_topology *topology, uint8_t *edge, unsigned int out, unsigned int up, uint32_t span, uint32_t cl)
{
    uint8_t *block = beside(topology, edge, out, 0), *next;
    uint32_t k;
    int whole = 1;

    if (block == NULL)
        return 0;
    for (k = 0; k < span - 1; ++k) {
        next = beside(topology, block, up, 0);
        if (next != NULL)
            block = next;
        else
            whole = 0;
    }
    if (!whole)
        return 0;
    for (k = 0; k != span; ++k) {
        if (block != NULL)
            number(topology, block, cl);
        block = beside(topology, block, (up + 2) & 3, 0);
    }
    return 1;
}

/* The first 2 x 2 square around each picked block, grown on sides 0 and 2 by
 * its height, then on sides 3 and 1 by the new width.
 */
static void squares(lumi_topology *topology)
{
    uint8_t *image = topology->image, *block, *n[4], *a, *b, *corner = NULL, *edge, *o;
    uint32_t i, c, w, h, cl;
    unsigned int k;

    for (i = 0; i < lumi_topology_count(topology); ++i) {
        block = pick(topology, i);
        if (cluster_of(topology, block) != 0 || family(topology, load32(block + LUMI_TOPOLOGY_UID)) == SEABOARD)
            continue;
        for (k = 0; k < 4; ++k)
            n[k] = beside(topology, block, k, 0);
        /* Sides 1-2, 2-3, 3-0, then 0-1. */
        for (k = 1; k <= 4; ++k) {
            a = n[k & 3];
            b = n[(k + 1) & 3];
            corner = beside(topology, a, (k + 1) & 3, 0);
            if (a != NULL && b != NULL && corner != NULL)
                break;
        }
        if (k > 4)
            continue;
        c = load32(image + LUMI_TOPOLOGY_NEXT_CLUSTER);
        number(topology, block, c);
        number(topology, n[k & 3], c);
        number(topology, corner, c);
        number(topology, n[(k + 1) & 3], c);
        if (cluster_of(topology, block) == 0)
            continue;
        o = origin(topology, block);
        w = extent(topology, o, 2);
        h = extent(topology, o, 1);
        cl = cluster_of(topology, o);
        edge = o;
        while (grow(topology, edge, 0, 1, h, cl)) {
            ++w;
            if ((edge = beside(topology, edge, 0, cl)) == NULL)
                break;
        }
        edge = walk(topology, o, 2, cl);
        while (grow(topology, edge, 2, 1, h, cl)) {
            ++w;
            if ((edge = beside(topology, edge, 2, cl)) == NULL)
                break;
        }
        o = origin(topology, block);
        cl = cluster_of(topology, o);
        edge = o;
        while (grow(topology, edge, 3, 2, w, cl))
            if ((edge = beside(topology, edge, 3, cl)) == NULL)
                break;
        edge = walk(topology, o, 1, cl);
        while (grow(topology, edge, 1, 2, w, cl))
            if ((edge = beside(topology, edge, 1, cl)) == NULL)
                break;
        store32(image + LUMI_TOPOLOGY_NEXT_CLUSTER, load32(image + LUMI_TOPOLOGY_NEXT_CLUSTER) + 1);
    }
}

/* Rows (back 0, forth 2) and columns (3, 1): from each unnumbered picked
 * block to the end of its line on side back, then the blocks on side forth
 * numbered in pairs. The number advances only when the picked block got it.
 */
static void lines(lumi_topology *topology, unsigned int back, unsigned int forth)
{
    uint8_t *image = topology->image, *block, *edge;
    uint32_t i, c, steps, count;

    for (i = 0; i < lumi_topology_count(topology); ++i) {
        block = pick(topology, i);
        if (cluster_of(topology, block) != 0)
            continue;
        count = lumi_topology_count(topology);
        edge = walk(topology, block, back, 0);
        c = load32(image + LUMI_TOPOLOGY_NEXT_CLUSTER);
        for (steps = 0; beside(topology, edge, forth, 0) != NULL && steps <= count; ++steps) {
            number(topology, edge, c);
            edge = beside(topology, edge, forth, 0);
            if (edge != NULL)
                number(topology, edge, c);
        }
        if (cluster_of(topology, block) != 0)
            store32(image + LUMI_TOPOLOGY_NEXT_CLUSTER, c + 1);
    }
}

/* Record 0's cluster: size from its origin, place counted from its current
 * value, the first master flag among records 0..62 of the cluster, the count
 * of index bytes in it and the first record's uid for each.
 */
static void place(lumi_topology *topology)
{
    uint8_t *image = topology->image, *self = lumi_topology_record(topology, 0), *record, *block, *next;
    uint32_t cl = cluster_of(topology, self), count = lumi_topology_count(topology), n, i, j, k;
    uint8_t master;

    block = origin(topology, self);
    store32(image + LUMI_TOPOLOGY_WIDTH, extent(topology, block, 2));
    store32(image + LUMI_TOPOLOGY_HEIGHT, extent(topology, block, 1));
    block = self;
    while ((next = beside(topology, block, 0, cl)) != NULL &&
           load32(image + LUMI_TOPOLOGY_X) < load32(image + LUMI_TOPOLOGY_WIDTH)) {
        store32(image + LUMI_TOPOLOGY_X, load32(image + LUMI_TOPOLOGY_X) + 1);
        block = next;
    }
    while ((block = beside(topology, block, 3, cl)) != NULL &&
           load32(image + LUMI_TOPOLOGY_Y) < load32(image + LUMI_TOPOLOGY_HEIGHT))
        store32(image + LUMI_TOPOLOGY_Y, load32(image + LUMI_TOPOLOGY_Y) + 1);
    master = self[LUMI_TOPOLOGY_MASTER];
    if (cl != 0) {
        master = 0;
        for (j = 0; j < LUMI_TOPOLOGY_RECORDS; ++j) {
            record = lumi_topology_record(topology, j);
            if (cluster_of(topology, record) == cl && record[LUMI_TOPOLOGY_MASTER] != 0) {
                master = record[LUMI_TOPOLOGY_MASTER];
                break;
            }
        }
    }
    image[LUMI_TOPOLOGY_CLUSTER_MASTER] = master;
    if (cl == 0) {
        store32(image + LUMI_TOPOLOGY_BLOCKS, 1);
        store32(image + LUMI_TOPOLOGY_BLOCK_IDS, count != 0 ? load32(self + LUMI_TOPOLOGY_UID) : 0);
        return;
    }
    for (n = 0, j = 0; j < 64; ++j)
        if (load32(image + LUMI_TOPOLOGY_CLUSTER + 4 * j) == cl)
            ++n;
    store32(image + LUMI_TOPOLOGY_BLOCKS, n);
    for (i = 0, j = 0; i != n; ++i, ++j) {
        while (load32(image + LUMI_TOPOLOGY_CLUSTER + 4 * j) != cl)
            ++j;
        for (k = 0; k < count && lumi_topology_record(topology, k)[LUMI_TOPOLOGY_INDEX] != j; ++k)
            ;
        store32(image + LUMI_TOPOLOGY_BLOCK_IDS + 4 * i,
                k < count ? load32(lumi_topology_record(topology, k) + LUMI_TOPOLOGY_UID) : 0);
    }
}

int lumi_topology_recompute(lumi_topology *topology)
{
    uint8_t *image = topology->image, *self = lumi_topology_record(topology, 0);
    uint8_t count = lumi_topology_count(topology);

    /* The first pick reads record 126's index byte, past the image. */
    if (count != 1 && image[LUMI_TOPOLOGY_ACTIVE] != 0 && count > INSIDE_RECORDS)
        return LUMI_KEYS_UNSUPPORTED;
    store32(image + LUMI_TOPOLOGY_NEXT_CLUSTER, 1);
    store32(image + LUMI_TOPOLOGY_WIDTH, 1);
    store32(image + LUMI_TOPOLOGY_HEIGHT, 1);
    store32(image + LUMI_TOPOLOGY_BLOCKS, 1);
    image[LUMI_TOPOLOGY_CLUSTER_MASTER] = self[LUMI_TOPOLOGY_MASTER];
    store32(image + LUMI_TOPOLOGY_X, 0);
    store32(image + LUMI_TOPOLOGY_Y, 0);
    zero_words(image + LUMI_TOPOLOGY_CLUSTER, 64);
    zero_words(image + LUMI_TOPOLOGY_VISITED, 16);
    zero_words(image + LUMI_TOPOLOGY_BLOCK_IDS, 64);
    if (count == 1) {
        store32(image + LUMI_TOPOLOGY_BLOCK_IDS, load32(self + LUMI_TOPOLOGY_UID));
        return LUMI_KEYS_OK;
    }
    if (image[LUMI_TOPOLOGY_ACTIVE] == 0)
        return LUMI_KEYS_OK;
    if (count > 3)
        squares(topology);
    lines(topology, 0, 2);
    lines(topology, 3, 1);
    place(topology);
    return LUMI_KEYS_OK;
}
