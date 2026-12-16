#include "lumi_store.h"

#include "lumi_fix.h"

#include <stddef.h>

/* No entries in docs/STOCK_QUIRKS.md (docs/fixes/store.md has each).
 * GUARD: the last check before a word goes out: only into the store's four sectors or to
 * FLASH_CR. KEEP: a headed sector that still has a live entry is not erased (stock erases
 * one whose marker is 0xFFFFFFFF, and the sector it has just compacted into itself).
 * CONFIG: a setting that does not fit its byte is clamped to the byte, where the replica
 * returns LUMI_KEYS_INVALID, which stops the application. */
#ifndef LUMI_FIX_STORE_GUARD
#define LUMI_FIX_STORE_GUARD LUMI_FIX
#endif
#ifndef LUMI_FIX_STORE_KEEP
#define LUMI_FIX_STORE_KEEP LUMI_FIX
#endif
#ifndef LUMI_FIX_STORE_CONFIG
#define LUMI_FIX_STORE_CONFIG LUMI_FIX
#endif

#define HEADER_SIZE 0x28u /* tag[3], flags, length, checksum[8], name[16], 8 unused */
#define LIVE 0x80u        /* flags bit 7; stock clears it to delete an entry */

#define FLASH_KEYR 0x40023C04u
#define FLASH_SR 0x40023C0Cu
#define FLASH_CR 0x40023C10u
#define SR_BSY 0x10000u
#define CR_PG 0x1u
#define CR_SER 0x2u
#define CR_STRT 0x10000u
#define CR_LOCK 0x80000000u
#define PROGRAM_LAST 0x08013FFFu /* stock refuses a program whose end passes this */
#define NO_SECTOR 0xFFFFFFFFu

static const char block_name[] = "Block Config 0";
static const char program_name[] = "littlefoot_v1";

/* An entry header as stock's parser reads it. */
typedef struct {
    uint32_t length;
    uint8_t key[8];
    char tag[3];
    char name[LUMI_STORE_NAME_SIZE + 1];
} header;

static uint32_t bus8(lumi_store *store, uint32_t address)
{
    return store->bus->read(store->bus->context, address, 1) & 0xFFu;
}

static uint32_t bus32(lumi_store *store, uint32_t address)
{
    return store->bus->read(store->bus->context, address, 4);
}

static void bus_write(lumi_store *store, uint32_t address, uint32_t value)
{
    if (LUMI_FIX_STORE_GUARD && address - LUMI_STORE_BASE >= LUMI_STORE_SIZE && address != FLASH_CR)
        return;
    store->bus->write(store->bus->context, address, value);
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static int32_t to_i32(uint32_t value)
{
    return value <= 0x7FFFFFFFu ? (int32_t)value : -(int32_t)~value - 1;
}

static void copy_key(uint8_t *to, const uint8_t *from)
{
    unsigned int i;

    for (i = 0; i < 8; ++i)
        to[i] = from[i];
}

static int same_key(const uint8_t *a, const uint8_t *b)
{
    unsigned int i;

    for (i = 0; i < 8; ++i)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static uint32_t sector_base(uint32_t sector)
{
    return (sector + 0x2001u) * LUMI_STORE_SECTOR_SIZE;
}

static int data_none(lumi_store_data data)
{
    return data.address == 0 && data.buffer == NULL;
}

static uint32_t data8(lumi_store *store, lumi_store_data data, uint32_t offset)
{
    return data.buffer != NULL ? data.buffer[offset] : bus8(store, data.address + offset);
}

static uint32_t data32(lumi_store *store, lumi_store_data data, uint32_t offset)
{
    const uint8_t *p;

    if (data.buffer == NULL)
        return bus32(store, data.address + offset);
    p = data.buffer + offset;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Stock 0x08025D9C: FF 00 .. for no entry or an erased one. */
static void key_of(lumi_store *store, uint32_t entry, uint8_t key[8])
{
    unsigned int i;

    key[0] = 0xFF;
    for (i = 1; i < 8; ++i)
        key[i] = 0;
    if (entry != 0 && bus8(store, entry) != 0xFF)
        for (i = 0; i < 8; ++i)
            key[i] = (uint8_t)bus8(store, entry + 8 + i);
}

/* Stock 0x080299AC, in its read order. Its flags outputs are used by no caller here. */
static void parse(lumi_store *store, uint32_t entry, header *h)
{
    uint32_t first, i;

    h->length = 0;
    h->tag[0] = 'N';
    h->tag[1] = 'U';
    h->tag[2] = 'L';
    for (i = 0; i <= LUMI_STORE_NAME_SIZE; ++i)
        h->name[i] = '\0';
    if (entry == 0) {
        key_of(store, 0, h->key);
        return;
    }
    first = bus8(store, entry);
    if (first != 0xFF) {
        h->tag[2] = (char)bus8(store, entry + 2);
        h->tag[1] = (char)bus8(store, entry + 1);
        h->tag[0] = (char)first;
        for (i = 0; i < LUMI_STORE_NAME_SIZE; ++i)
            h->name[i] = (char)bus8(store, entry + 0x10 + i);
        h->length = bus32(store, entry + 4);
    }
    key_of(store, entry, h->key);
    (void)bus8(store, entry + 3);
}

/* The bytes from this address to the end of its sector. */
static uint32_t left(uint32_t entry)
{
    return LUMI_STORE_SECTOR_SIZE - (entry & (LUMI_STORE_SECTOR_SIZE - 1));
}

/* With the fix: whether the entry's header and data lie in its sector. */
static int inside(uint32_t entry, uint32_t length)
{
    return left(entry) >= HEADER_SIZE && length <= left(entry) - HEADER_SIZE;
}

/* The walk's step over an entry: header and data padded to a word, wrapping at 32 bits.
 * Fixed (S17): 0 for a step that stands still, wraps or passes the sector's end; the chain
 * ends at such an entry. A step that stock takes inside the sector stays stock's, whatever
 * the length says (a header cut off by a power cut has length 0xFFFFFFFF: step 0x28).
 */
static uint32_t span(uint32_t entry, uint32_t length)
{
    uint32_t step = ((0u - length) & 3u) + length + HEADER_SIZE;

    return LUMI_FIX_S17 && step - 1 >= left(entry) ? 0 : step;
}

/* Stock 0x08029A48: the entry after entry in the sector (entry 0 or the sector
 * base: the first), the next live one when live; 0 at the end. Steps wrap at 32
 * bits. A step to address 0 reaches stock's udf.
 * Fixed (S17, S2): the chain also ends at an entry whose step leaves the sector and where
 * no header fits before the sector's end, so every entry returned has its header in the
 * sector, and nothing is read outside it.
 */
static uint32_t walk(lumi_store *store, uint32_t entry, uint32_t sector, uint32_t live)
{
    uint32_t base = 0, step;
    header h;

    if (LUMI_FIX_S17 && sector >= LUMI_STORE_SECTORS)
        return 0;
    if (sector < LUMI_STORE_SECTORS) {
        base = sector_base(sector);
        if (entry == 0 || entry == base) {
            if (bus8(store, base) == 0xFF || bus8(store, base + 8) == 0xFF)
                return 0;
            entry = base + 8;
            if (!live || (bus8(store, base + 0xB) & LIVE))
                return entry;
        }
    } else if (entry == 0) {
        return 0;
    }
    do {
        if (entry == 0) {
            store->bus->trap(store->bus->context);
            return 0;
        }
        if (bus8(store, entry) == 0xFF)
            return 0;
        parse(store, entry, &h);
        step = span(entry, h.length);
        if (LUMI_FIX_S17 && step == 0)
            return 0;
        entry += step;
        if (base + LUMI_STORE_SECTOR_SIZE <= entry)
            return 0;
        if (LUMI_FIX_S2 && left(entry) < HEADER_SIZE)
            return 0;
    } while (live && !(bus8(store, entry + 3) & LIVE));
    return bus8(store, entry) == 0xFF ? 0 : entry;
}

static uint32_t first_of(uint32_t sector)
{
    return sector < LUMI_STORE_SECTORS ? sector_base(sector) : 0;
}

/* Stock 0x08029B5C: the bytes left after the sector's entries (all) or its live ones.
 * Fixed (S17): a chain that ends in an entry leaving the sector has no room after it (stock
 * adds its length, and the next entry is then written wherever the sum points); among the
 * live ones such an entry takes no room, as a compaction drops it.
 */
static uint32_t room(lumi_store *store, uint32_t sector, uint32_t all)
{
    uint32_t used = 8, entry, step;
    header h;

    for (entry = walk(store, first_of(sector), sector, all ^ 1u); entry != 0;
         entry = walk(store, entry, sector, all ^ 1u)) {
        parse(store, entry, &h);
        step = span(entry, h.length);
        if (LUMI_FIX_S17 && step == 0 && all)
            return 0;
        used += step;
    }
    return LUMI_STORE_SECTOR_SIZE - used;
}

/* Stock 0x0802CC94: the sector's live entries. */
static uint32_t count(lumi_store *store, uint32_t sector)
{
    uint32_t entry, live = 0;

    for (entry = walk(store, first_of(sector), sector, 1); entry != 0;
         entry = walk(store, entry, sector, 1))
        ++live;
    return live;
}

/* Stock 0x08029AC8: the first live entry with this header key, sectors in order. */
static uint32_t find_key(lumi_store *store, const uint8_t key[8])
{
    uint32_t sector, entry;
    uint8_t found[8];

    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        for (entry = walk(store, sector_base(sector), sector, 1); entry != 0;
             entry = walk(store, entry, sector, 1)) {
            key_of(store, entry, found);
            if (same_key(found, key))
                return entry;
        }
    return 0;
}

/* The length the writer reads at a find_key() result: 0 for none or an erased first byte. */
static uint32_t length_at(lumi_store *store, uint32_t entry)
{
    if (entry == 0 || bus8(store, entry) == 0xFF)
        return 0;
    return bus32(store, entry + 4);
}

static void wait_ready(const lumi_store_bus *bus)
{
    while (bus->read(bus->context, FLASH_SR, 4) & SR_BSY)
        ;
}

/* Stock 0x0802C6B8: both keys for as long as CR reads locked. */
static void unlock(const lumi_store_bus *bus)
{
    while (bus->read(bus->context, FLASH_CR, 4) & CR_LOCK) {
        wait_ready(bus);
        bus->write(bus->context, FLASH_KEYR, 0x45670123u);
        bus->write(bus->context, FLASH_KEYR, 0xCDEF89ABu);
    }
}

/* Stock 0x08022888 (vtable +4): PG, then PSIZE x32 in two writes; word programs,
 * the first 0xFF-filled around an unaligned start with 4 - (destination & 3)
 * source bytes; PG stays set and LOCK is set at the end. 0 if refused.
 */
static int program(lumi_store *store, uint32_t destination, lumi_store_data source, uint32_t length)
{
    uint32_t aligned = destination & ~3u, head = (aligned - destination) & 3u, at = aligned;
    uint32_t offset, i;

    /* Fixed (S13): refused when any byte lies outside the store, and no sum that wraps. */
    if (LUMI_FIX_S13 ? destination - LUMI_STORE_BASE > LUMI_STORE_SIZE ||
                           length > LUMI_STORE_SIZE - (destination - LUMI_STORE_BASE)
                     : destination < LUMI_STORE_BASE || destination + length > PROGRAM_LAST)
        return 0;
    if (data_none(source))
        return 0;
    unlock(store->bus);
    wait_ready(store->bus);
    bus_write(store, FLASH_CR, bus32(store, FLASH_CR) | CR_PG);
    bus_write(store, FLASH_CR, bus32(store, FLASH_CR) | 0x200u);
    bus_write(store, FLASH_CR, bus32(store, FLASH_CR) & ~0x100u);
    if (destination & 3u) {
        uint32_t word = 0xFFFFFFFFu, shift = (destination & 3u) * 8;

        for (i = 0; i < head; ++i, shift += 8)
            word = (word & ~(0xFFu << shift)) | data8(store, source, i) << shift;
        bus_write(store, aligned, word);
        at = aligned + 4;
        wait_ready(store->bus);
    }
    for (offset = head; offset < length; offset += 4) {
        uint32_t size = offset + 4 < length ? 4 : length - offset, word = 0xFFFFFFFFu;

        for (i = 0; i < size; ++i)
            word = (word & ~(0xFFu << 8 * i)) | data8(store, source, offset + i) << 8 * i;
        bus_write(store, at + (offset & ~3u), word);
        wait_ready(store->bus);
    }
    wait_ready(store->bus);
    bus_write(store, FLASH_CR, bus32(store, FLASH_CR) | CR_LOCK);
    return 1;
}

/* Stock 0x08022830 (vtable +0): SER, SNB cleared, SNB sector + 1 and STRT, one
 * CR write each; LOCK after two waits.
 */
int lumi_store_sector_erase(const lumi_store_bus *bus, uint32_t sector)
{
    if (bus == NULL || bus->read == NULL || bus->write == NULL || sector >= LUMI_STORE_SECTORS)
        return 0;
    unlock(bus);
    wait_ready(bus);
    bus->write(bus->context, FLASH_CR, bus->read(bus->context, FLASH_CR, 4) | CR_SER);
    bus->write(bus->context, FLASH_CR, bus->read(bus->context, FLASH_CR, 4) & ~0x78u);
    bus->write(bus->context, FLASH_CR, bus->read(bus->context, FLASH_CR, 4) | (sector + 1) << 3);
    bus->write(bus->context, FLASH_CR, bus->read(bus->context, FLASH_CR, 4) | CR_STRT);
    wait_ready(bus);
    wait_ready(bus);
    bus->write(bus->context, FLASH_CR, bus->read(bus->context, FLASH_CR, 4) | CR_LOCK);
    return 1;
}

static int erase(lumi_store *store, uint32_t sector)
{
    return lumi_store_sector_erase(store->bus, sector);
}

/* Stock 0x080285C4: a one-byte program clearing the live bit. Entries are
 * word-aligned, so the program takes the one byte.
 */
static void delete_entry(lumi_store *store, uint32_t entry)
{
    uint8_t flags = (uint8_t)(bus8(store, entry + 3) & 0x7Fu);
    lumi_store_data source = {0, &flags};

    (void)program(store, entry + 3, source, 1);
}

/* Whether two entries have the same length, checksum and name. */
static int same_entry(lumi_store *store, uint32_t a, uint32_t b)
{
    uint32_t i;

    for (i = 4; i < 0x20; ++i)
        if (bus8(store, a + i) != bus8(store, b + i))
            return 0;
    return 1;
}

/* With the fix (S7): whether the entry at copy is a whole, live copy of entry: the same
 * length, checksum and name, and data that has the checksum.
 */
static int copied(lumi_store *store, uint32_t copy, uint32_t entry)
{
    uint32_t length = bus32(store, copy + 4), i;
    uint8_t sum[8] = {0};

    if (!(bus8(store, copy + 3) & LIVE) || !same_entry(store, copy, entry) || !inside(copy, length))
        return 0;
    for (i = 0; i != length; ++i)
        sum[i & 7] ^= (uint8_t)bus8(store, copy + HEADER_SIZE + i);
    for (i = 0; i < 8; ++i)
        if (sum[i] != bus8(store, copy + 8 + i))
            return 0;
    return 1;
}

/* Stock 0x08028122: from active + 1, cyclically, the first sector whose first
 * byte is erased; active if none.
 */
static uint32_t next_sector(lumi_store *store)
{
    uint32_t sector = store->active + 1;

    if (sector > 3)
        sector = 0;
    while (bus8(store, sector_base(sector)) != 0xFF && sector != store->active)
        sector = sector + 1 == LUMI_STORE_SECTORS ? 0 : sector + 1;
    return sector;
}

/* Stock 0x08028510: the first 32 words erased. Sector 4 is address 0. */
int lumi_store_sector_blank(const lumi_store_bus *bus, uint32_t sector)
{
    uint32_t base = sector == 4 ? 0 : sector_base(sector), offset;

    if (bus == NULL || bus->read == NULL)
        return 0;
    for (offset = 0; offset < 0x80; offset += 4)
        if (bus->read(bus->context, base + offset, 4) != 0xFFFFFFFFu)
            return 0;
    return 1;
}

static int blank(lumi_store *store, uint32_t sector)
{
    return lumi_store_sector_blank(store->bus, sector);
}

static int headed(lumi_store *store, uint32_t base)
{
    static const char mark[] = "BFS1";
    unsigned int i;

    for (i = 0; i < 4; ++i)
        if (bus8(store, base + i) != (uint8_t)mark[i])
            return 0;
    return 1;
}

/* Stock 0x08029BB0: an erased sector first gets BFS1 and the next counter value;
 * then the header and the data where the sector's entries end, if they fit.
 */
static int write_entry(lumi_store *store, const lumi_store_record *record, uint32_t sector)
{
    uint8_t bytes[HEADER_SIZE];
    lumi_store_data source = {0, NULL};
    uint32_t base, at, i;

    if (sector >= LUMI_STORE_SECTORS)
        return 0;
    base = sector_base(sector);
    if (bus8(store, base) == 0xFF) {
        uint8_t mark[8] = {'B', 'F', 'S', '1'};

        ++store->counter;
        put32(mark + 4, store->counter);
        source.buffer = mark;
        (void)program(store, base, source, 8);
    }
    if (record->length + HEADER_SIZE > room(store, sector, 1))
        return 0;
    at = base + (LUMI_STORE_SECTOR_SIZE - room(store, sector, 1));
    for (i = 0; i < 3; ++i)
        bytes[i] = (uint8_t)record->tag[i];
    bytes[3] = record->bit6 ? 0xC7 : 0x87;
    put32(bytes + 4, record->length);
    copy_key(bytes + 8, record->key);
    for (i = 0; i < LUMI_STORE_NAME_SIZE; ++i)
        bytes[0x10 + i] = (uint8_t)record->name[i];
    put32(bytes + 0x20, 0);
    put32(bytes + 0x24, 0xFFFFFFFFu);
    source.buffer = bytes;
    (void)program(store, at, source, HEADER_SIZE);
    return program(store, at + HEADER_SIZE, record->data, record->length);
}

/* Stock 0x0802CBA0: the key and name of the live entry at index, sectors in
 * order; FF 00 .. and an empty name past the last.
 */
static void entry_at(lumi_store *store, uint32_t index, uint8_t key[8], char name[LUMI_STORE_NAME_SIZE + 1])
{
    uint32_t sector, entry, i = 0;
    unsigned int c;
    header h;

    key_of(store, 0, key);
    for (c = 0; c <= LUMI_STORE_NAME_SIZE; ++c)
        name[c] = '\0';
    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        for (entry = walk(store, sector_base(sector), sector, 1); entry != 0;
             entry = walk(store, entry, sector, 1), ++i)
            if (i == index) {
                parse(store, entry, &h);
                copy_key(key, h.key);
                for (c = 0; c <= LUMI_STORE_NAME_SIZE; ++c)
                    name[c] = h.name[c];
                return;
            }
}

void lumi_store_record_init(lumi_store_record *record)
{
    unsigned int i;

    record->data.address = 0;
    record->data.buffer = NULL;
    record->length = 0;
    key_of(NULL, 0, record->key);
    copy_key(record->stored, record->key);
    record->tag[0] = 'N';
    record->tag[1] = 'U';
    record->tag[2] = 'L';
    for (i = 0; i <= LUMI_STORE_NAME_SIZE; ++i)
        record->name[i] = '\0';
    record->replace = 1;
    record->bit6 = 0;
}

void lumi_store_set_name(char name[LUMI_STORE_NAME_SIZE + 1], const char *source)
{
    unsigned int i;

    for (i = 0; i <= LUMI_STORE_NAME_SIZE; ++i) {
        name[i] = *source;
        if (*source != '\0')
            ++source;
    }
}

void lumi_store_init(lumi_store *store, const lumi_store_bus *bus)
{
    uint32_t sector;
    unsigned int i;

    store->bus = bus;
    for (i = 0; i < LUMI_STORE_RECORDS; ++i)
        lumi_store_record_init(&store->record[i]);
    store->active = 0;
    store->counter = 0;
    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        if (bus32(store, sector_base(sector) + 4) - 1u < 0xFFFFFFFEu)
            store->active = sector;
}

void lumi_store_boot_erase(lumi_store *store)
{
    uint32_t sector;

    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        if (!blank(store, sector) && !headed(store, sector_base(sector)))
            (void)erase(store, sector);
}

void lumi_store_checksum(lumi_store *store, lumi_store_record *record, lumi_store_data data,
                         uint32_t length)
{
    uint32_t lane, i;

    if (data_none(data) || length >= 0x100000u)
        return;
    record->data = data;
    record->length = length;
    if (data.buffer != NULL) {
        /* Lane by lane: Apple clang 21 at -O2 (arm64) vectorized the key[i & 7] ^= data[i]
         * form with 64-byte writes over its 8-byte accumulator, overwriting the stack.
         */
        for (lane = 0; lane < 8; ++lane) {
            uint8_t sum = 0;

            for (i = lane; i < length; i += 8)
                sum ^= data.buffer[i];
            record->key[lane] = sum;
        }
        return;
    }
    for (lane = 0; lane < 8; ++lane)
        record->key[lane] = 0;
    for (i = 0; i != length; ++i)
        record->key[i & 7] ^= (uint8_t)bus8(store, data.address + i);
}

lumi_store_record *lumi_store_open(lumi_store *store, const uint8_t key[8])
{
    uint32_t entry = find_key(store, key), i;
    lumi_store_data data = {0, NULL};
    lumi_store_record *record;
    header h;

    if (entry == 0)
        return NULL;
    for (i = 0; i < LUMI_STORE_RECORDS && !data_none(store->record[i].data); ++i)
        ;
    if (i == LUMI_STORE_RECORDS)
        return NULL;
    record = &store->record[i];
    parse(store, entry, &h);
    /* Fixed (S2): data that leaves the sector is not read; the entry is deleted as one
     * whose checksum fails. */
    if (LUMI_FIX_S2 && !inside(entry, h.length)) {
        delete_entry(store, entry);
        return NULL;
    }
    copy_key(record->stored, h.key);
    record->replace = 0;
    data.address = entry + HEADER_SIZE;
    lumi_store_checksum(store, record, data, h.length);
    for (i = 0; i < 3; ++i)
        record->tag[i] = h.tag[i];
    for (i = 0; i <= LUMI_STORE_NAME_SIZE; ++i)
        record->name[i] = h.name[i];
    if (!same_key(record->stored, record->key)) {
        delete_entry(store, entry);
        if (LUMI_FIX_S16)
            lumi_store_close(record);
        return NULL;
    }
    return record;
}

void lumi_store_close(lumi_store_record *record)
{
    record->data.address = 0;
    record->data.buffer = NULL;
    record->length = 0;
}

lumi_store_record *lumi_store_find_name(lumi_store *store, const char *name)
{
    uint32_t total = 0, sector, index;

    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        total += count(store, sector);
    for (index = 0; index != total; ++index) {
        char found[LUMI_STORE_NAME_SIZE + 1];
        lumi_store_record *record;
        uint8_t key[8];
        unsigned int i;

        entry_at(store, index, key, found);
        for (i = 0; name[i] != '\0'; ++i)
            if (name[i] != found[i] || i == LUMI_STORE_NAME_SIZE)
                break;
        if (name[i] != '\0' || found[i] != '\0')
            continue;
        record = lumi_store_open(store, key);
        if (record != NULL)
            return record;
        /* Fixed (S1): when the open has deleted an entry, at this index or before it, the
         * search starts again over the entries left. */
        if (LUMI_FIX_S1) {
            uint32_t now = 0;

            for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
                now += count(store, sector);
            if (now < total) {
                total = now;
                index = 0u - 1u;
            }
        }
    }
    return NULL;
}

/* Fixed (S7): the entry's live copies go with it. A compaction move cut off between its
 * copy and its delete leaves two; a save or a delete that took one would bring the other,
 * older one back.
 */
void lumi_store_delete_key(lumi_store *store, const uint8_t key[8])
{
    uint32_t entry = find_key(store, key), sector, other;

    if (entry == 0)
        return;
    if (LUMI_FIX_S7)
        for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
            for (other = walk(store, sector_base(sector), sector, 1); other != 0;
                 other = walk(store, other, sector, 1))
                if (other != entry && same_entry(store, other, entry))
                    delete_entry(store, other);
    delete_entry(store, entry);
}

/* The erase; with keep (the fixes), not of a headed sector that has a live entry. */
static void erase_dead(lumi_store *store, uint32_t sector, int keep)
{
    if (keep && sector < LUMI_STORE_SECTORS && headed(store, sector_base(sector)) && count(store, sector) != 0)
        return;
    (void)erase(store, sector);
}

/* Stock's cleanup of a sector: its live entries in chain order until one opens
 * with its own key, each other one deleted by key; then the erase of a sector
 * that is not blank and not BFS1, or has marker 0xFFFFFFFF or no live entry.
 */
static void clean_sector(lumi_store *store, uint32_t sector)
{
    uint32_t base = sector_base(sector), entry;
    int bfs1;

    for (entry = walk(store, base, sector, 1); entry != 0; entry = walk(store, entry, sector, 1)) {
        lumi_store_record *opened;
        uint8_t key[8], got[8];

        key_of(store, entry, key);
        opened = lumi_store_open(store, key);
        if (opened != NULL) {
            lumi_store_close(opened);
            copy_key(got, opened->key);
        } else if (LUMI_FIX_S9) {
            continue; /* fixed: the open has deleted what failed; on to the next entry */
        } else {
            /* Stock uses the open's result unchecked: a record at address 0. */
            bus_write(store, 0, 0);
            bus_write(store, 4, 0);
            put32(got, bus32(store, 8));
            put32(got + 4, bus32(store, 0xC));
        }
        if (same_key(key, got))
            break;
        lumi_store_delete_key(store, key);
    }
    bfs1 = headed(store, base);
    if (blank(store, sector))
        return;
    if (!bfs1 || bus32(store, base + 4) == 0xFFFFFFFFu || count(store, sector) == 0)
        erase_dead(store, sector, LUMI_FIX_STORE_KEEP);
}

/* Stock's compaction: count(from) rounds, round i moving the live entry the
 * walk reaches i + 1 steps on (round 0: the first); a move deletes the entry,
 * then writes its copy into sector.
 */
static void compact(lumi_store *store, uint32_t from, uint32_t sector)
{
    uint32_t rounds = count(store, from), round, entry = 0, step;

    for (round = 0; round != rounds; ++round) {
        lumi_store_record *opened;
        uint8_t key[8];

        if (LUMI_FIX_S6) {
            /* Fixed: every live entry once, in chain order. */
            entry = walk(store, round == 0 ? sector_base(from) : entry, from, 1);
            if (entry == 0)
                break;
        } else {
            entry = walk(store, sector_base(from), from, 1);
            if (round != 0 || entry == 0) {
                step = 0;
                do
                    entry = walk(store, entry, from, 1);
                while (++step <= round);
                if (entry == 0)
                    continue;
            }
        }
        key_of(store, entry, key);
        opened = lumi_store_open(store, key);
        if (opened == NULL)
            continue;
        if (LUMI_FIX_S7) {
            /* Fixed: the copy first, and the source deleted only once the copy reads back
             * whole. Without room, or with a copy that is not the entry's, the source stays. */
            uint32_t copy = sector_base(sector) + (LUMI_STORE_SECTOR_SIZE - room(store, sector, 1));

            if (write_entry(store, opened, sector) && copied(store, copy, entry))
                delete_entry(store, entry);
            lumi_store_close(opened);
            continue;
        }
        delete_entry(store, entry);
        (void)write_entry(store, opened, sector);
        lumi_store_close(opened);
        (void)walk(store, entry, from, 1); /* stock drops the result */
    }
}

/* With the fix (S12), before the old entry is deleted: whether the writer will then find a
 * sector for a new entry that the active one has no room for. It cleans the sectors first,
 * as the writer does after the delete; that removes only what fails its checksum and
 * sectors without a live entry. The old entry's sector counts as blank when the old entry
 * is its last live one.
 */
static int placeable(lumi_store *store, uint32_t need, uint32_t free_live, uint32_t from)
{
    uint32_t sector, blanks = 0;

    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        clean_sector(store, sector);
    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        if (bus8(store, sector_base(sector)) == 0xFF || (sector == from && count(store, sector) == 1))
            ++blanks;
    return need <= free_live ? blanks != 0 : blanks >= 3 && need <= LUMI_STORE_SECTOR_SIZE - 8;
}

void lumi_store_write(lumi_store *store, const lumi_store_record *record)
{
    lumi_store_record r = *record;
    uint32_t entry, free_all, free_live, total = 0, need, old = 0, from, sector, blanks;

    if (data_none(r.data) || r.length == 0)
        return;
    entry = find_key(store, r.key);
    if (entry != 0 && r.length == length_at(store, entry))
        return;
    free_all = room(store, store->active, 1);
    free_live = room(store, store->active, 0);
    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        total += room(store, sector, 0);
    need = r.length + HEADER_SIZE;
    from = store->active;
    if (r.replace) {
        lumi_store_record *found = lumi_store_find_name(store, r.name);

        if (found != NULL) {
            copy_key(r.stored, found->key);
            r.replace = 0;
            lumi_store_close(found);
        }
    }
    if (!r.replace) {
        old = length_at(store, find_key(store, r.stored)) + HEADER_SIZE;
        entry = find_key(store, r.stored) - LUMI_STORE_BASE;
        from = entry < LUMI_STORE_SIZE ? entry >> 14 : NO_SECTOR;
        free_live = room(store, from, 0);
    }
    if (LUMI_FIX_S11 && old + total < 0x8000u) /* fixed: where stock's difference wraps */
        return;
    if (old + total - 0x8000u < need) /* unsigned, as stock's */
        return;
    if (!r.replace) {
        /* Fixed (S12): the old entry stays when the new one will find no sector. */
        if (LUMI_FIX_S12 && free_all < need && !placeable(store, need, free_live, from))
            return;
        lumi_store_delete_key(store, r.stored);
        for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
            clean_sector(store, sector);
    }
    if (free_all < need) {
        if (need <= free_live) {
            store->active = next_sector(store);
            if (!write_entry(store, &r, store->active) || from > 3)
                return;
            sector = store->active;
            if (sector > 3)
                return;
            /* Fixed (KEEP): the cleanup has erased the old entry's sector and the new entry
             * went into it; stock moves the new entry within it and then erases it. */
            if (LUMI_FIX_STORE_KEEP && sector == from)
                return;
            free_all = room(store, sector, 1);
            if (free_all < LUMI_STORE_SECTOR_SIZE - room(store, from, 0))
                return;
            compact(store, from, sector);
            /* With S7 an entry whose copy failed is still in the old sector. */
            erase_dead(store, from, LUMI_FIX_STORE_KEEP || LUMI_FIX_S7);
            return;
        }
        blanks = 0;
        for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
            if (bus8(store, sector_base(sector)) == 0xFF)
                ++blanks;
        if (blanks < 3)
            return;
        store->active = next_sector(store);
    }
    (void)write_entry(store, &r, store->active);
}

static void slot_name(char name[sizeof block_name], unsigned int slot)
{
    unsigned int i;

    for (i = 0; i < sizeof block_name; ++i)
        name[i] = block_name[i];
    name[sizeof block_name - 2] = (char)('0' + slot);
}

void lumi_store_load_block(lumi_store *store, lumi_config_table *table, unsigned int slot)
{
    char name[sizeof block_name];
    lumi_store_record *record;
    uint32_t records, i;

    if (slot >= 10)
        return;
    slot_name(name, slot);
    record = lumi_store_find_name(store, name);
    if (record == NULL)
        return;
    /* Fixed (S2): only the records the entry's length holds. */
    if (LUMI_FIX_S2 && record->length < 2)
        records = 0;
    else
        records = data8(store, record->data, 1);
    if (LUMI_FIX_S2 && records > (record->length - 2) / 16)
        records = (record->length - 2) / 16;
    for (i = 0; i < records; ++i) {
        uint32_t at = i * 16 + 2;
        int32_t index, value, lower, upper;
        lumi_config_entry *entry;

        if (!lumi_config_table_find(table, data8(store, record->data, at), &index))
            continue;
        entry = &table->entries[index];
        value = to_i32(data32(store, record->data, at + 4));
        lower = to_i32(data32(store, record->data, at + 8));
        upper = to_i32(data32(store, record->data, at + 12));
        entry->value = value;
        entry->min = lower;
        entry->max = upper;
        if (lower < value)
            lower = value;
        entry->value = upper < lower ? upper : lower;
    }
    if (LUMI_FIX_S16)
        lumi_store_close(record);
}

void lumi_store_save_block(lumi_store *store, const lumi_config_table *table, unsigned int slot)
{
    uint8_t data[LUMI_STORE_BLOCK_SIZE];
    char name[sizeof block_name];
    lumi_store_data source = {0, NULL};
    lumi_store_record record;
    uint32_t records = 0, i;

    if (slot >= 10)
        return;
    lumi_store_record_init(&record);
    record.tag[0] = 'L';
    record.tag[1] = 'F';
    record.tag[2] = 'C';
    for (i = 0; i < sizeof data; ++i)
        data[i] = 0;
    source.buffer = data;
    lumi_store_checksum(store, &record, source, LUMI_STORE_BLOCK_SIZE);
    slot_name(name, slot);
    lumi_store_set_name(record.name, name);
    record.bit6 = 1;
    data[0] = (uint8_t)slot;
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i) {
        const lumi_config_entry *entry = &table->entries[i];

        if ((entry->save != 0 || entry->id < 3 || entry->id == 9 || entry->id == 40) &&
            records != 0xFF && 2 + 16 * (records + 1) <= LUMI_STORE_BLOCK_SIZE) {
            uint8_t *at = data + 2 + 16 * records;

            put32(at, entry->id);
            put32(at + 4, (uint32_t)entry->value);
            put32(at + 8, (uint32_t)entry->min);
            put32(at + 12, (uint32_t)entry->max);
            data[1] = (uint8_t)++records;
        }
    }
    lumi_store_checksum(store, &record, source, 2 + 16 * records);
    lumi_store_write(store, &record);
}

void lumi_store_save_program(lumi_store *store, lumi_store_data program, uint32_t length)
{
    lumi_store_record created, *record = lumi_store_find_name(store, program_name);

    if (record == NULL) {
        lumi_store_record_init(&created);
        created.tag[0] = 'L';
        created.tag[1] = 'F';
        created.tag[2] = 'F';
        lumi_store_set_name(created.name, program_name);
        record = &created;
    }
    lumi_store_checksum(store, record, program, length);
    lumi_store_write(store, record);
    lumi_store_close(record);
}

void lumi_store_delete_all(lumi_store *store)
{
    uint32_t total = 0, sector, index;

    for (sector = 0; sector < LUMI_STORE_SECTORS; ++sector)
        total += count(store, sector);
    for (index = 0; index != total; ++index) {
        char name[LUMI_STORE_NAME_SIZE + 1];
        uint8_t key[8];

        entry_at(store, LUMI_FIX_S8 ? 0 : index, key, name); /* fixed: the first still live */
        lumi_store_delete_key(store, key);
    }
}

/* The ids keys_config reads, each with a slot 1.. in found[] (the mode's pressure and glide ids
 * are all eight the mode can pick). */
enum { WANTED_COUNT = 31 };
static const uint8_t wanted_slot[256] = {
    [20] = 1,  [2] = 2,   [0] = 3,   [10] = 4,  [15] = 5,  [16] = 6,  [14] = 7,  [4] = 8,
    [5] = 9,   [8] = 10,  [24] = 11, [13] = 12, [32] = 13, [3] = 14,  [41] = 15, [30] = 16,
    [1] = 17,  [9] = 18,  [40] = 19, [102] = 20, [103] = 21, [109] = 22, [110] = 23, [116] = 24,
    [117] = 25, [123] = 26, [124] = 27,
#if LUMI_FIX_V14
    [76] = 28, /* the program's velocity curve; ahead of 102 in the table, so the pass is as long */
#endif
};

/* The first entry of each wanted id, from one pass over the table: what a search per id finds. */
static void find_wanted(const lumi_config_table *table, const lumi_config_entry *found[WANTED_COUNT])
{
    const lumi_config_entry *entry = table->entries, *end = entry + LUMI_CONFIG_ENTRIES;
    unsigned int k, left = WANTED_COUNT - 4 + LUMI_FIX_V14; /* 27 wanted ids, 28 with V14 */

#pragma clang loop unroll(full)
    for (k = 0; k < WANTED_COUNT; ++k)
        found[k] = NULL;
#pragma clang loop unroll_count(4)
    for (; entry != end; ++entry) {
        unsigned int slot = wanted_slot[entry->id];

        if (slot != 0 && found[slot] == NULL) {
            found[slot] = entry;
            if (--left == 0)
                break;
        }
    }
}

static int byte_of(const lumi_config_entry *entry, int upper, uint8_t *out)
{
    int32_t value;

    if (entry == NULL)
        return 0;
    value = upper ? entry->max : entry->value;
    if (value < 0 || value > 255) {
        if (!LUMI_FIX_STORE_CONFIG)
            return 0;
        value = value < 0 ? 0 : 255; /* fixed: the nearest byte */
    }
    *out = (uint8_t)value;
    return 1;
}

static int signed_of(const lumi_config_entry *entry, int8_t *out)
{
    int32_t value;

    if (entry == NULL)
        return 0;
    value = entry->value;
    if (value < -128 || value > 127) {
        if (!LUMI_FIX_STORE_CONFIG)
            return 0;
        value = value < 0 ? -128 : 127; /* fixed: the nearest byte */
    }
    *out = (int8_t)value;
    return 1;
}

static int keys_config(const lumi_config_table *table, lumi_keys_config *config, int with_chord)
{
    const lumi_config_entry *f[WANTED_COUNT];
    lumi_keys_config next;
    unsigned int mode;
    size_t i;

    if (table == NULL || config == NULL)
        return LUMI_KEYS_INVALID;
    find_wanted(table, f);
    if (f[1] == NULL)
        return LUMI_KEYS_INVALID;
    next.board_variant = config->board_variant;
    next.key_handler = config->key_handler;
    next.arpeggiator = 0;
    next.chord = 0;
    mode = (uint8_t)f[1]->value; /* stock 0x080235E4 */
    if (mode > 3)
        mode = 3;
    if (!(byte_of(f[2], 0, &next.midi_mode) &&
          byte_of(f[3], 0, &next.channel) &&
          byte_of(f[4], 0, &next.velocity_sensitivity) &&
          byte_of(f[5], 0, &next.fixed_velocity) &&
          byte_of(f[6], 0, &next.fixed_velocity_value) &&
          byte_of(f[7], 0, &next.lift_sensitivity) &&
          byte_of(f[7], 1, &next.lift_sensitivity_max) &&
          signed_of(f[8], &next.octave) &&
          signed_of(f[9], &next.transpose) &&
          signed_of(f[10], &next.topology_octave) &&
          (!with_chord || byte_of(f[11], 0, &next.chord)) &&
          byte_of(f[21 + 2 * mode], 0, &next.pressure) &&
          byte_of(f[20 + 2 * mode], 0, &next.glide) &&
          byte_of(f[12], 0, &next.pressure_sensitivity) &&
          byte_of(f[12], 1, &next.pressure_sensitivity_max) &&
          byte_of(f[13], 0, &next.aftertouch_mode) &&
          byte_of(f[14], 0, &next.bend_range) &&
          byte_of(f[15], 0, &next.glide_semitones) &&
          byte_of(f[16], 0, &next.bend_owner) &&
          byte_of(f[17], 0, &next.channel_end) &&
          byte_of(f[18], 0, &next.mpe_members) &&
          byte_of(f[19], 0, &next.mpe_zone)))
        return LUMI_KEYS_INVALID;
#if LUMI_FIX_V14
    /* No entry, or one outside a byte with STORE_CONFIG off: no curve. */
    next.velocity_mark = 0;
    (void)byte_of(f[28], 0, &next.velocity_mark);
#endif
    /* Byte-wise, as copy_config() in lumi_keys.c: no unaligned memcpy in the M4F link. */
    for (i = 0; i < sizeof next; ++i)
        ((uint8_t *)config)[i] = ((const uint8_t *)&next)[i];
    return LUMI_KEYS_OK;
}

int lumi_store_keys_config(const lumi_config_table *table, lumi_keys_config *config)
{
    return keys_config(table, config, 1);
}

int lumi_store_keys_config_live(const lumi_config_table *table, lumi_keys_config *config)
{
    return keys_config(table, config, 0);
}

int lumi_store_chord_config(const lumi_config_table *table, lumi_chord_config *config)
{
    unsigned int i, seen = 0;
    int32_t value[5] = {0, 0, 0, 0, 0}; /* chord, scale, key, transpose, slide_cc */

    if (table == NULL || config == NULL)
        return LUMI_KEYS_INVALID;
    /* Stock's getter returns the whole value, or zero when the id is absent.
     * Bounds can be replaced by stored records or a LittleFoot range call.
     * One pass takes the first entry of each of the five ids, as five searches do. */
    for (i = 0; i < LUMI_CONFIG_ENTRIES && seen != 0x1Fu; ++i) {
        unsigned int slot;

        switch (table->entries[i].id) {
        case 24: slot = 0; break;
        case 22: slot = 1; break;
        case 27: slot = 2; break;
        case 5: slot = 3; break;
        case 6: slot = 4; break;
        default: continue;
        }
        if (!(seen >> slot & 1u)) {
            seen |= 1u << slot;
            value[slot] = table->entries[i].value;
        }
    }
    config->chord = value[0];
    config->scale = value[1];
    config->key = value[2];
    config->transpose = value[3];
    config->slide_cc = value[4];
    return LUMI_KEYS_OK;
}
