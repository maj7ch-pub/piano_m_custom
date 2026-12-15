#include "lumi_topology.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static lumi_topology topology, before;

static uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void store32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t word(uint32_t offset)
{
    return load32(topology.image + offset);
}

/* The recompute clears all 64 block id words; below 64 blocks the last stays clear. */
static void mark(void)
{
    topology.image[LUMI_TOPOLOGY_BLOCK_IDS + 4 * 63] = 0xAA;
}

static int recomputed(void)
{
    return topology.image[LUMI_TOPOLOGY_BLOCK_IDS + 4 * 63] == 0;
}

static uint32_t put_uid(uint8_t *m, uint32_t o, uint32_t uid)
{
    m[o] = (uint8_t)(uid >> 21 & 0x7F);
    m[o + 1] = (uint8_t)(uid >> 14 & 0x7F);
    m[o + 2] = (uint8_t)(uid >> 7 & 0x7F);
    m[o + 3] = (uint8_t)(uid & 0x7F);
    return o + 4;
}

/* One block at o: version "1.3.9", 90 degrees, channels 2..4, and when far is
 * nonzero one port, slot, naming far. Returns the offset after it.
 */
static uint32_t put_record(uint8_t *m, uint32_t o, uint32_t uid, uint8_t index, uint8_t flags, const char *serial,
                           const char *name, uint8_t slot, uint32_t far)
{
    uint32_t i, n = (uint32_t)strlen(name);

    o = put_uid(m, o, uid);
    m[o++] = index;
    m[o++] = 0x21;
    m[o++] = flags;
    m[o++] = 0x10;
    m[o++] = 1;
    m[o++] = 3;
    m[o++] = 1;
    for (i = 0; i < 16; ++i)
        m[o++] = (uint8_t)serial[i];
    m[o++] = (uint8_t)n;
    for (i = 0; i < n; ++i)
        m[o++] = (uint8_t)name[i];
    m[o++] = 5;
    for (i = 0; i < 5; ++i)
        m[o++] = (uint8_t)"1.3.9"[i];
    m[o++] = far ? 1 : 0;
    if (far) {
        m[o++] = slot;
        o = put_uid(m, o, far);
    }
    return o;
}

static uint8_t x_byte = 0x42;

/* The header, and the checksum and F7 after the records ending at o. */
static uint16_t finish(uint8_t *m, uint32_t o, uint8_t first, uint8_t total, uint8_t here)
{
    static const uint8_t header[] = {0xF0, 0x00, 0x21, 0x10, 0x75, 0x30};
    uint8_t check = (uint8_t)o;
    uint32_t i;

    memcpy(m, header, sizeof header);
    m[6] = first;
    m[7] = total;
    m[8] = here;
    m[9] = x_byte;
    m[10] = 0x3E;
    for (i = 0; i < o; ++i)
        check = (uint8_t)((check << 1 | check >> 7) ^ m[i]);
    m[o] = check & 0x7F;
    m[o + 1] = 0xF7;
    return (uint16_t)(o + 2);
}

#define A_UID 0x1234u
#define B_UID 0x5678u
#define A_SERIAL "LKB0000000000001"
#define B_SERIAL "LKB0000000000002"

/* A (record 0, flags as given) on port 3 to B (index 1) on port 5. */
static uint16_t pair(uint8_t *m, uint8_t a_flags, const char *b_name)
{
    uint32_t o = put_record(m, 11, A_UID, 0, a_flags, A_SERIAL, "LUMI Keys", 3, B_UID);

    o = put_record(m, o, B_UID, 1, 0, B_SERIAL, b_name, 5, A_UID);
    return finish(m, o, 0, 2, 2);
}

static int message(const uint8_t *m, uint16_t length, uint32_t readable, int *changed)
{
    return lumi_topology_message(&topology, m, length, readable, changed);
}

static void test_boot(void)
{
    uint8_t *record;

    lumi_topology_init(&topology);
    assert(lumi_topology_count(&topology) == 0 && lumi_topology_master(&topology) == 0);
    assert(topology.image[0xBE8] == 1 && topology.image[LUMI_TOPOLOGY_BLOCKS] == 1);
    record = lumi_topology_record(&topology, 62);
    assert(record[0x16] == 0x10 && record[LUMI_TOPOLOGY_RANGE] == 0xF1 && record[LUMI_TOPOLOGY_INDEX] == 0);
    assert(topology.image[LUMI_TOPOLOGY_STAGING + LUMI_TOPOLOGY_RANGE] == 0xF1);
    assert(lumi_topology_find(&topology, 0) == NULL && !lumi_topology_present(&topology, 0));
}

static void test_valid(void)
{
    uint8_t record[LUMI_TOPOLOGY_RECORD_SIZE] = {0};

    memcpy(record, "LKB0123456789ABC", 16);
    assert(!lumi_topology_valid(record)); /* uid 0 */
    record[LUMI_TOPOLOGY_UID] = 1;
    assert(lumi_topology_valid(record));
    record[15] = 0;
    assert(!lumi_topology_valid(record));
    memcpy(record, "LKC0123456789ABC", 16);
    assert(!lumi_topology_valid(record));
    memcpy(record, "SBB0123456789ABC", 16);
    assert(lumi_topology_valid(record));
}

static void test_pair(void)
{
    uint8_t m[512] = {0}, *record, *link;
    uint16_t length = pair(m, 0x06, "LUMI Keys");
    int changed;

    lumi_topology_init(&topology);
    mark();
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(changed && recomputed() && lumi_topology_count(&topology) == 2);
    assert(lumi_topology_master(&topology) == 1);
    /* Keyboards link on ports 0/1 and 6/7 only: no cluster, record 0 alone. */
    assert(word(LUMI_TOPOLOGY_CLUSTER) == 0 && word(LUMI_TOPOLOGY_CLUSTER + 4) == 0);
    assert(word(LUMI_TOPOLOGY_BLOCKS) == 1 && word(LUMI_TOPOLOGY_BLOCK_IDS) == A_UID);
    assert(topology.image[LUMI_TOPOLOGY_CLUSTER_MASTER] == 1);
    record = lumi_topology_record(&topology, 0);
    assert(load32(record + LUMI_TOPOLOGY_UID) == A_UID && record[0x15] == 0x21 && record[0x16] == 0x10);
    assert(record[0x17] == 0 && record[0x18] == 1 && record[0x19] == 1 && record[0x1A] == 0);
    assert(record[LUMI_TOPOLOGY_ROTATION] == 90 && record[LUMI_TOPOLOGY_RANGE] == 0x31);
    assert(memcmp(record, A_SERIAL, 16) == 0 && memcmp(record + LUMI_TOPOLOGY_NAME, "LUMI Keys", 10) == 0);
    assert(memcmp(record + LUMI_TOPOLOGY_VERSION, "1.3.9", 6) == 0 && record[LUMI_TOPOLOGY_PORT_COUNT] == 1);
    assert(load32(record + LUMI_TOPOLOGY_PORT + 4 * 3) == B_UID);
    assert(load32(topology.image + LUMI_TOPOLOGY_OFFSET_X) == 2);
    assert(load32(topology.image + LUMI_TOPOLOGY_OFFSET_Y) == 0xFFFFFFFEu);
    assert(lumi_topology_find(&topology, B_UID) == lumi_topology_record(&topology, 1));
    assert(lumi_topology_present(&topology, 1) && !lumi_topology_present(&topology, 2));
    /* One link, lower uid first. */
    link = topology.image + LUMI_TOPOLOGY_LINKS;
    assert(topology.image[LUMI_TOPOLOGY_LINK_COUNT] == 1 && topology.image[LUMI_TOPOLOGY_LINK_COUNT + 1] == 0);
    assert(load32(link) == A_UID && load32(link + 4) == B_UID && link[8] == 3 && link[9] == 5);

    /* The same again changes nothing. */
    mark();
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(!changed && !recomputed());
    /* A new name is a change without a link rebuild. */
    length = pair(m, 0x06, "LUMI Key");
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(changed && !recomputed());
}

static void test_sequence(void)
{
    uint8_t m[512] = {0};
    uint16_t length;
    int changed;

    lumi_topology_init(&topology);
    mark();
    length = finish(m, put_record(m, 11, A_UID, 0, 0x02, A_SERIAL, "A", 3, B_UID), 0, 2, 1);
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(!changed && lumi_topology_count(&topology) == 0 && topology.image[LUMI_TOPOLOGY_NEXT] == 1);
    /* Out of sequence: only the offsets are taken. */
    x_byte = 0x50;
    length = finish(m, put_record(m, 11, B_UID, 1, 0, B_SERIAL, "B", 5, A_UID), 2, 2, 1);
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(!changed && topology.image[LUMI_TOPOLOGY_NEXT] == 1 && lumi_topology_count(&topology) == 0);
    assert(load32(topology.image + LUMI_TOPOLOGY_OFFSET_X) == 0x10);
    x_byte = 0x42;
    length = finish(m, length - 2, 1, 2, 1);
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(changed && recomputed() && lumi_topology_count(&topology) == 2);
    assert(topology.image[LUMI_TOPOLOGY_LINK_COUNT] == 1);
    /* A bad checksum: nothing, not even the offsets. */
    memcpy(&before, &topology, sizeof topology);
    x_byte = 0x50;
    length = finish(m, length - 2, 0, 2, 1);
    x_byte = 0x42;
    m[length - 2] ^= 1;
    assert(message(m, length, length, &changed) == LUMI_KEYS_OK);
    assert(!changed && memcmp(&before, &topology, sizeof topology) == 0);
}

static void test_unsupported(void)
{
    uint8_t m[512] = {0};
    uint32_t o;
    uint16_t length;
    unsigned int i;
    int changed;

    /* A record reaching past the readable bytes. */
    lumi_topology_init(&topology);
    memcpy(&before, &topology, sizeof topology);
    o = put_record(m, 11, A_UID, 0, 0x02, A_SERIAL, "A", 3, B_UID);
    put_record(m, o, B_UID, 1, 0, B_SERIAL, "B", 5, A_UID);
    length = finish(m, o + 10, 0, 2, 2);
    assert(message(m, length, length, &changed) == LUMI_KEYS_UNSUPPORTED);
    assert(!changed && memcmp(&before, &topology, sizeof topology) == 0);
    /* Within readable bytes past the length, stock's reads go on. */
    assert(message(m, length, sizeof m, &changed) == LUMI_KEYS_OK);
    assert(topology.image[LUMI_TOPOLOGY_NEXT] == 2 && lumi_topology_count(&topology) == 2);

    /* More than 63 records. */
    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_NEXT] = 60;
    memcpy(&before, &topology, sizeof topology);
    o = 11;
    for (i = 0; i < 4; ++i)
        o = put_record(m, o, A_UID + i, (uint8_t)i, 0, A_SERIAL, "A", 0, 0);
    length = finish(m, o, 60, 64, 4);
    assert(message(m, length, length, &changed) == LUMI_KEYS_UNSUPPORTED);
    assert(!changed && memcmp(&before, &topology, sizeof topology) == 0);
}

static void test_long_name(void)
{
    uint8_t m[512] = {0}, *record;
    uint16_t length;
    unsigned int i;
    int changed;

    /* 20 name bytes are taken; the 21st, 'U', is read as the version length
     * (33 at most), and the version runs over the checksum and F7.
     */
    lumi_topology_init(&topology);
    mark();
    lumi_topology_record(&topology, 62)[LUMI_TOPOLOGY_UID] = 7;
    lumi_topology_record(&topology, 62)[0] = 'L';
    length = finish(m, put_record(m, 11, A_UID, 0, 0x02, A_SERIAL, "ABCDEFGHIJKLMNOPQRSTU", 0, 0), 0, 1, 1);
    assert(message(m, length, sizeof m, &changed) == LUMI_KEYS_OK);
    assert(changed && recomputed() && lumi_topology_count(&topology) == 1);
    assert(word(LUMI_TOPOLOGY_BLOCK_IDS) == A_UID && word(LUMI_TOPOLOGY_BLOCKS) == 1);
    record = lumi_topology_record(&topology, 0);
    assert(memcmp(record + LUMI_TOPOLOGY_NAME, "ABCDEFGHIJKLMNOPQRST", 20) == 0 && record[0x74] == 0);
    assert(record[LUMI_TOPOLOGY_VERSION] == 5 && record[LUMI_TOPOLOGY_VERSION + 1] == '1');
    assert(record[LUMI_TOPOLOGY_VERSION + 7] == m[length - 2] && record[LUMI_TOPOLOGY_VERSION + 8] == 0xF7);
    assert(record[LUMI_TOPOLOGY_PORT_COUNT] == 0);
    /* Every record after the last has its uid cleared, and only its uid. */
    for (i = 1; i < LUMI_TOPOLOGY_RECORDS; ++i)
        assert(load32(lumi_topology_record(&topology, i) + LUMI_TOPOLOGY_UID) == 0);
    assert(lumi_topology_record(&topology, 62)[0] == 'L');
}

/* Record i for the recompute: serial, uid, index byte, master flag, port count. */
static uint8_t *block(unsigned int i, const char *serial, uint32_t uid, uint8_t index, uint8_t master, uint8_t ports)
{
    uint8_t *record = lumi_topology_record(&topology, i);

    memcpy(record, serial, 16);
    store32(record + LUMI_TOPOLOGY_UID, uid);
    record[LUMI_TOPOLOGY_INDEX] = index;
    record[LUMI_TOPOLOGY_MASTER] = master;
    record[LUMI_TOPOLOGY_PORT_COUNT] = ports;
    return record;
}

static void link_port(uint8_t *record, unsigned int port, uint32_t uid)
{
    store32(record + LUMI_TOPOLOGY_PORT + 4 * port, uid);
}

static void expect_cluster(uint32_t next, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint8_t master,
                           const uint32_t *ids, uint32_t n)
{
    uint32_t i;

    assert(word(LUMI_TOPOLOGY_NEXT_CLUSTER) == next && word(LUMI_TOPOLOGY_WIDTH) == w);
    assert(word(LUMI_TOPOLOGY_HEIGHT) == h && word(LUMI_TOPOLOGY_X) == x && word(LUMI_TOPOLOGY_Y) == y);
    assert(topology.image[LUMI_TOPOLOGY_CLUSTER_MASTER] == master && word(LUMI_TOPOLOGY_BLOCKS) == n);
    for (i = 0; i < 64; ++i)
        assert(word(LUMI_TOPOLOGY_BLOCK_IDS + 4 * i) == (i < n ? ids[i] : 0));
}

/* Keyboards link on side 0 (ports 0/1) and side 2 (ports 6/7); the far block
 * names this one on a port of the other parity. Record 0 is the right end.
 */
static void test_keyboard_row(void)
{
    static const uint32_t ids[] = {1, 2, 3};
    uint8_t *left, *middle, *right;
    unsigned int i;

    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 3;
    right = block(0, "LKB0000000000003", 3, 2, 0, 1);
    left = block(1, "LKB0000000000001", 1, 0, 0, 1);
    middle = block(2, "LKB0000000000002", 2, 1, 1, 2);
    link_port(left, 7, 2);
    link_port(middle, 0, 1);
    link_port(middle, 7, 3);
    link_port(right, 0, 2);
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    /* The row numbered 1 from its left end; record 0 two to the right. */
    for (i = 0; i < 64; ++i)
        assert(word(LUMI_TOPOLOGY_CLUSTER + 4 * i) == (i < 3 ? 1u : 0u));
    for (i = 0; i < 64; ++i)
        assert(topology.image[LUMI_TOPOLOGY_VISITED + i] == (i < 3));
    expect_cluster(2, 3, 1, 2, 0, 1, ids, 3);

    /* Without the reverse port the row ends at the middle one; record 0 is
     * alone, measured along unnumbered neighbours.
     */
    link_port(right, 0, 0);
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    assert(word(LUMI_TOPOLOGY_CLUSTER) == 1 && word(LUMI_TOPOLOGY_CLUSTER + 4) == 1);
    assert(word(LUMI_TOPOLOGY_CLUSTER + 8) == 0);
    expect_cluster(2, 1, 1, 0, 0, 0, ids + 2, 1);
}

/* Four Lightpads at rotation 0 (sides 0..3 on ports 6/7, 0/1, 2/3, 4/5): P Q
 * over R S, sides 2 and 1 on the even port, 0 and 3 on the odd one. Record 0
 * is S.
 */
static void test_lightpad_square(void)
{
    static const uint32_t ids[] = {0x11, 0x12, 0x13, 0x14};
    uint8_t *p, *q, *r, *s;
    unsigned int i;

    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 4;
    s = block(0, "LPB0000000000014", 0x14, 3, 0, 2);
    p = block(1, "LPB0000000000011", 0x11, 0, 0, 2);
    q = block(2, "LPM0000000000012", 0x12, 1, 1, 2);
    r = block(3, "LPB0000000000013", 0x13, 2, 0, 2);
    link_port(p, 2, 0x12);
    link_port(p, 0, 0x13);
    link_port(q, 7, 0x11);
    link_port(q, 0, 0x14);
    link_port(r, 2, 0x14);
    link_port(r, 5, 0x11);
    link_port(s, 7, 0x13);
    link_port(s, 5, 0x12);
    store32(topology.image + LUMI_TOPOLOGY_X, 9);
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    for (i = 0; i < 64; ++i)
        assert(word(LUMI_TOPOLOGY_CLUSTER + 4 * i) == (i < 4 ? 1u : 0u));
    expect_cluster(2, 2, 2, 1, 1, 1, ids, 4);

    /* P turned by 90 degrees has R on side 2 and Q on side 3: the square is
     * P, R, R's side-3 neighbour P itself, Q; S joins on side 1. X reaches the
     * width and Y the height.
     */
    p[LUMI_TOPOLOGY_ROTATION] = 90;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    for (i = 0; i < 64; ++i)
        assert(word(LUMI_TOPOLOGY_CLUSTER + 4 * i) == (i < 4 ? 1u : 0u));
    expect_cluster(2, 1, 2, 1, 2, 1, ids, 4);
}

static void test_recompute_bounds(void)
{
    static const uint32_t none[] = {0};

    /* Clustering off: the reset only, record 0's master flag kept. */
    lumi_topology_init(&topology);
    topology.image[LUMI_TOPOLOGY_COUNT] = 3;
    topology.image[LUMI_TOPOLOGY_ACTIVE] = 0;
    block(0, "LKB0000000000003", 3, 2, 1, 0);
    store32(topology.image + LUMI_TOPOLOGY_CLUSTER + 4 * 5, 7);
    store32(topology.image + LUMI_TOPOLOGY_Y, 4);
    topology.image[LUMI_TOPOLOGY_VISITED + 1] = 1;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    assert(word(LUMI_TOPOLOGY_CLUSTER + 4 * 5) == 0 && topology.image[LUMI_TOPOLOGY_VISITED + 1] == 0);
    expect_cluster(1, 1, 1, 0, 0, 1, none, 1);

    /* One block: its uid whatever the switch. */
    topology.image[LUMI_TOPOLOGY_COUNT] = 1;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    assert(word(LUMI_TOPOLOGY_BLOCK_IDS) == 3 && word(LUMI_TOPOLOGY_BLOCKS) == 1);

    /* No records, clustering on: record 0's stale uid is not taken. */
    topology.image[LUMI_TOPOLOGY_COUNT] = 0;
    topology.image[LUMI_TOPOLOGY_ACTIVE] = 1;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
    expect_cluster(1, 1, 1, 0, 0, 1, none, 1);

    /* From 127 records the first pick reads past the image. */
    topology.image[LUMI_TOPOLOGY_COUNT] = 127;
    memcpy(&before, &topology, sizeof topology);
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_UNSUPPORTED);
    assert(memcmp(&before, &topology, sizeof topology) == 0);
    topology.image[LUMI_TOPOLOGY_ACTIVE] = 0;
    assert(lumi_topology_recompute(&topology) == LUMI_KEYS_OK);
}

int main(void)
{
    test_boot();
    test_valid();
    test_pair();
    test_sequence();
    test_unsupported();
    test_long_name();
    test_keyboard_row();
    test_lightpad_square();
    test_recompute_bounds();
    puts("lumi_topology tests passed");
    return 0;
}
