/* TEST ONLY: oracle. Stock's start-up constructor through the address map, or
 * one of its callees: not in the image (build_application.py's ORACLE).
 * scripts/construct_direct_differential.py checks lumi_application_construct.c
 * against it. */
#include "lumi_store_shared.h"
#include "lumi_config_shared.h"

#include <stddef.h>

#define BASE 0x08004000u
#define SECTOR_SIZE 0x4000u
#define HEADER_SIZE 0x28u
#define FLASH_KEYR 0x40023C04u
#define FLASH_SR 0x40023C0Cu
#define FLASH_CR 0x40023C10u

/* Native caller-local values are not invented addresses on the shared bus. */
typedef struct {
    uint32_t address;
    const uint8_t *local;
} source;

typedef struct {
    uint32_t length;
    uint8_t key[8];
    uint8_t tag[3];
    uint8_t name[17];
} header;

static int ready(const lumi_store_shared_env *e)
{
    return e != NULL && e->bus != NULL && e->bus->read != NULL && e->bus->write != NULL;
}

static uint32_t get(const lumi_store_shared_env *e, uint32_t at, unsigned int size)
{
    return e->bus->read(e->bus->context, at, size);
}

static void put(const lumi_store_shared_env *e, uint32_t at, unsigned int size, uint32_t value)
{
    e->bus->write(e->bus->context, at, size, value);
}

static uint32_t read_source(const lumi_store_shared_env *e, source s, uint32_t offset,
                            unsigned int size)
{
    uint32_t value = 0, i;
    if (s.local == NULL)
        return get(e, s.address + offset, size);
    for (i = 0; i < size; ++i)
        value |= (uint32_t)s.local[offset + i] << (8u * i);
    return value;
}

static void word(uint8_t *to, uint32_t value)
{
    unsigned int i;
    for (i = 0; i < 4; ++i)
        to[i] = (uint8_t)(value >> (8u * i));
}

static uint32_t local_word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int32_t signed_word(uint32_t value)
{
    return value <= 0x7FFFFFFFu ? (int32_t)value : -(int32_t)~value - 1;
}

static uint32_t base(uint32_t sector)
{
    return (sector + 0x2001u) << 14;
}

static void empty_name(const lumi_store_shared_env *e, uint8_t out[17])
{
    uint32_t i, at = e->empty_name, byte;
    for (i = 0; i < 17; ++i) {
        byte = get(e, at, 1) & 255u;
        out[i] = (uint8_t)byte;
        if (byte != 0)
            ++at;
    }
}

static void key_of(const lumi_store_shared_env *e, uint32_t entry, uint8_t key[8])
{
    uint32_t i;
    word(key, 255);
    word(key + 4, 0);
    if (entry != 0 && get(e, entry, 1) != 255)
        for (i = 0; i < 8; ++i)
            key[i] = (uint8_t)get(e, entry + 8 + i, 1);
}

static void parse(const lumi_store_shared_env *e, uint32_t entry, header *h)
{
    uint32_t tag = get(e, e->null_tag, 2), tail = get(e, e->null_tag + 2, 1), first, i;
    h->length = 0;
    h->tag[0] = (uint8_t)tag;
    h->tag[1] = (uint8_t)(tag >> 8);
    h->tag[2] = (uint8_t)tail;
    empty_name(e, h->name);
    if (entry == 0) {
        word(h->key, 255);
        word(h->key + 4, 0);
        return;
    }
    first = get(e, entry, 1);
    if (first != 255) {
        h->tag[2] = (uint8_t)get(e, entry + 2, 1);
        h->tag[1] = (uint8_t)get(e, entry + 1, 1);
        h->tag[0] = (uint8_t)first;
        for (i = 0; i < 16; ++i)
            h->name[i] = (uint8_t)get(e, entry + 16 + i, 1);
        h->length = get(e, entry + 4, 4);
    }
    key_of(e, entry, h->key);
    (void)get(e, entry + 3, 1);
}

static uint32_t walk(const lumi_store_shared_env *e, uint32_t entry, uint32_t sector, uint32_t live)
{
    uint32_t start = 0;
    header h;
    if (sector < 4) {
        start = base(sector);
        if (entry == 0 || entry == start) {
            if (get(e, start, 1) == 255 || get(e, start + 8, 1) == 255)
                return 0;
            entry = start + 8;
            if (!live || (get(e, start + 11, 1) & 128u))
                return entry;
        }
    } else if (entry == 0) {
        return 0;
    }
    do {
        uint32_t first = get(e, entry, 1);
        if (entry == 0) {
            if (e->trap != NULL)
                e->trap(e->context);
            return 0;
        }
        if (first == 255)
            return 0;
        parse(e, entry, &h);
        entry += ((0u - h.length) & 3u) + h.length + HEADER_SIZE;
        if (entry >= start + SECTOR_SIZE)
            return 0;
    } while (live && !(get(e, entry + 3, 1) & 128u));
    return get(e, entry, 1) == 255 ? 0 : entry;
}

static uint32_t count(const lumi_store_shared_env *e, uint32_t sector)
{
    uint32_t entry = walk(e, sector < 4 ? base(sector) : 0, sector, 1), n = 0;
    for (; entry != 0; entry = walk(e, entry, sector, 1))
        ++n;
    return n;
}

static uint32_t room(const lumi_store_shared_env *e, uint32_t sector, uint32_t all)
{
    uint32_t used = 8, entry;
    header h;
    for (entry = walk(e, sector < 4 ? base(sector) : 0, sector, all ^ 1u); entry != 0;
         entry = walk(e, entry, sector, all ^ 1u)) {
        parse(e, entry, &h);
        used += ((0u - h.length) & 3u) + h.length + HEADER_SIZE;
    }
    return SECTOR_SIZE - used;
}

static int same(const uint8_t a[8], const uint8_t b[8])
{
    unsigned int i;
    for (i = 0; i < 8; ++i)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static uint32_t find_key(const lumi_store_shared_env *e, const uint8_t key[8])
{
    uint32_t sector, entry;
    uint8_t found[8];
    for (sector = 0; sector < 4; ++sector)
        for (entry = walk(e, base(sector), sector, 1); entry != 0;
             entry = walk(e, entry, sector, 1)) {
            key_of(e, entry, found);
            if (same(key, found))
                return entry;
        }
    return 0;
}

static void wait_ready(const lumi_store_shared_env *e)
{
    while (get(e, FLASH_SR, 4) & 0x10000u)
        ;
}

static void unlock(const lumi_store_shared_env *e)
{
    while (get(e, FLASH_CR, 4) & 0x80000000u) {
        wait_ready(e);
        put(e, FLASH_KEYR, 4, 0x45670123u);
        put(e, FLASH_KEYR, 4, 0xCDEF89ABu);
    }
}

static uint32_t program(const lumi_store_shared_env *e, uint32_t to, source s, uint32_t length)
{
    uint32_t at = to & ~3u, head = (at - to) & 3u, i, offset;
    if (to < BASE || to + length >= 0x08014000u || (s.address == 0 && s.local == NULL))
        return 0;
    unlock(e);
    wait_ready(e);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 1u);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 0x200u);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) & ~0x100u);
    if (to & 3u) {
        uint32_t value = 0xFFFFFFFFu, shift = (to & 3u) * 8u;
        for (i = 0; i < head; ++i, shift += 8)
            value = (value & ~(255u << shift)) | read_source(e, s, i, 1) << shift;
        put(e, at, 4, value);
        at += 4;
        wait_ready(e);
    }
    for (offset = head; offset < length; offset += 4) {
        uint32_t n = length - offset < 4 ? length - offset : 4, value = 0xFFFFFFFFu;
        for (i = 0; i < n; ++i)
            value = (value & ~(255u << (8u * i))) | read_source(e, s, offset + i, 1) << (8u * i);
        put(e, at + (offset & ~3u), 4, value);
        wait_ready(e);
    }
    wait_ready(e);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 0x80000000u);
    return 1;
}

static void erase(const lumi_store_shared_env *e, uint32_t sector)
{
    if (sector >= 4)
        return;
    unlock(e);
    wait_ready(e);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 2u);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) & ~0x78u);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | ((sector + 1u) << 3));
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 0x10000u);
    wait_ready(e);
    wait_ready(e);
    put(e, FLASH_CR, 4, get(e, FLASH_CR, 4) | 0x80000000u);
}

static void delete_entry(const lumi_store_shared_env *e, uint32_t store, uint32_t entry)
{
    uint8_t flags = (uint8_t)(get(e, entry + 3, 1) & 127u);
    uint32_t vtable = get(e, store, 4), method = get(e, vtable + 4, 4);
    source s = {0, &flags};
    if (method != e->program_method) {
        if (e->trap != NULL)
            e->trap(e->context);
        return;
    }
    (void)program(e, entry + 3, s, 1);
}

static void checksum(const lumi_store_shared_env *e, uint32_t record, uint32_t data, uint32_t length)
{
    uint8_t key[8] = {0};
    uint32_t i;
    if (data == 0 || length >= 0x100000u)
        return;
    put(e, record, 4, data);
    put(e, record + 4, 4, length);
    for (i = 0; i < length; ++i)
        key[i & 7u] ^= (uint8_t)get(e, data + i, 1);
    put(e, record + 8, 4, local_word(key));
    put(e, record + 12, 4, local_word(key + 4));
}

uint32_t lumi_store_shared_singleton(const lumi_store_shared_env *e)
{
    return ready(e) && e->store_singleton != NULL ? e->store_singleton(e->context) : 0;
}

uint32_t lumi_store_shared_open(const lumi_store_shared_env *e, uint32_t store,
                               uint32_t low, uint32_t high)
{
    uint8_t key[8], calculated[8];
    uint32_t entry, record, i, a, b;
    header h;
    if (!ready(e))
        return 0;
    word(key, low);
    word(key + 4, high);
    entry = find_key(e, key);
    if (entry == 0)
        return 0;
    for (i = 0; i < 32; ++i)
        if (get(e, store + 4 + 48u * i, 4) == 0)
            break;
    if (i == 32)
        return 0;
    record = store + 4 + 48u * i;
    parse(e, entry, &h);
    put(e, record + 16, 4, local_word(h.key));
    put(e, record + 20, 4, local_word(h.key + 4));
    put(e, record + 44, 1, 0);
    checksum(e, record, entry + HEADER_SIZE, h.length);
    put(e, record + 24, 2, (uint32_t)h.tag[0] | (uint32_t)h.tag[1] << 8);
    put(e, record + 26, 1, h.tag[2]);
    /* Stock copies four unaligned words and the terminating byte. */
    for (i = 0; i < 16; i += 8) {
        a = local_word(h.name + i);
        b = local_word(h.name + i + 4);
        put(e, record + 27 + i, 4, a);
        put(e, record + 31 + i, 4, b);
    }
    put(e, record + 43, 1, h.name[16]);
    word(calculated, get(e, record + 8, 4));
    word(calculated + 4, get(e, record + 12, 4));
    for (i = 0; i < 8; ++i)
        if (get(e, record + 16 + i, 1) != calculated[i]) {
            delete_entry(e, store, entry);
            return 0;
        }
    return record;
}

void lumi_store_shared_close(const lumi_address_bus *bus, uint32_t record)
{
    if (bus == NULL || bus->write == NULL)
        return;
    bus->write(bus->context, record, 4, 0);
    bus->write(bus->context, record + 4, 4, 0);
}

static void entry_at(const lumi_store_shared_env *e, uint32_t index, uint8_t key[8], uint8_t name[17])
{
    uint32_t sector, entry, i = 0, j;
    header h;
    word(key, 255);
    word(key + 4, 0);
    empty_name(e, name);
    for (sector = 0; sector < 4; ++sector)
        for (entry = walk(e, base(sector), sector, 1); entry != 0;
             entry = walk(e, entry, sector, 1), ++i)
            if (i == index) {
                parse(e, entry, &h);
                for (j = 0; j < 8; ++j)
                    key[j] = h.key[j];
                for (j = 0; j < 17; ++j)
                    name[j] = h.name[j];
                return;
            }
}

static uint32_t find_name(const lumi_store_shared_env *e, uint32_t store, source name)
{
    uint32_t total = 0, sector, index, i, byte;
    uint8_t key[8], found[17];
    for (sector = 0; sector < 4; ++sector)
        total += count(e, sector);
    for (index = 0; index != total; ++index) {
        entry_at(e, index, key, found);
        for (i = 0; ; ++i) {
            byte = read_source(e, name, i, 1);
            if (byte == 0) {
                if (found[i] == 0) {
                    uint32_t record = lumi_store_shared_open(e, store, local_word(key), local_word(key + 4));
                    if (record != 0)
                        return record;
                }
                break;
            }
            if (byte != found[i] || i == 16)
                break;
        }
    }
    return 0;
}

uint32_t lumi_store_shared_find_name(const lumi_store_shared_env *e, uint32_t store, uint32_t name)
{
    source s = {name, NULL};
    return ready(e) ? find_name(e, store, s) : 0;
}

void lumi_store_shared_delete_key(const lumi_store_shared_env *e, uint32_t store,
                                  uint32_t low, uint32_t high)
{
    uint8_t key[8];
    uint32_t entry;
    if (!ready(e))
        return;
    word(key, low);
    word(key + 4, high);
    entry = find_key(e, key);
    if (entry != 0)
        delete_entry(e, store, entry);
}

static uint32_t length_at(const lumi_store_shared_env *e, uint32_t entry)
{
    return entry == 0 || get(e, entry, 1) == 255 ? 0 : get(e, entry + 4, 4);
}

static uint32_t next_sector(const lumi_store_shared_env *e, uint32_t store)
{
    uint32_t active = get(e, store + 0x604, 4), sector = active + 1;
    if (sector >= 4)
        sector = 0;
    while (get(e, base(sector), 1) != 255 && sector != active)
        sector = sector + 1 == 4 ? 0 : sector + 1;
    return sector;
}

static uint32_t write_entry(const lumi_store_shared_env *e, uint32_t store, source r,
                             source payload, uint32_t sector)
{
    uint8_t bytes[HEADER_SIZE], mark[8], ignored_name[17];
    uint32_t at, i, value, low, high, length;
    source s = {0, bytes};
    if (sector >= 4)
        return 0;
    at = base(sector);
    if (get(e, at, 1) == 255) {
        value = get(e, store + 0x608, 4) + 1;
        word(mark, 0x31534642u);
        word(mark + 4, value);
        put(e, store + 0x608, 4, value);
        s.local = mark;
        (void)program(e, at, s, 8);
    }
    value = room(e, sector, 1);
    length = read_source(e, r, 4, 4);
    if (value < length + HEADER_SIZE)
        return 0;
    at += SECTOR_SIZE - room(e, sector, 1);
    empty_name(e, ignored_name);
    value = read_source(e, r, 24, 4);
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    for (i = 0; i < 16; i += 4)
        word(bytes + 16 + i, read_source(e, r, 27 + i, 4));
    (void)read_source(e, r, 43, 1);
    low = read_source(e, r, 8, 4);
    high = read_source(e, r, 12, 4);
    length = read_source(e, r, 4, 4);
    bytes[3] = read_source(e, r, 45, 1) != 0 ? 0xC7 : 0x87;
    word(bytes + 4, length);
    word(bytes + 8, low);
    word(bytes + 12, high);
    word(bytes + 32, 0);
    word(bytes + 36, 0xFFFFFFFFu);
    s.local = bytes;
    (void)program(e, at, s, HEADER_SIZE);
    payload.address = read_source(e, r, 0, 4);
    length = read_source(e, r, 4, 4);
    return program(e, at + HEADER_SIZE, payload, length);
}

static void clean_sector(const lumi_store_shared_env *e, uint32_t store, uint32_t sector)
{
    uint32_t start = base(sector), entry, opened, i, byte, signature, bfs = 1, blank = 1;
    uint8_t key[8], got[8];
    for (entry = walk(e, start, sector, 1); entry != 0; entry = walk(e, entry, sector, 1)) {
        key_of(e, entry, key);
        opened = lumi_store_shared_open(e, store, local_word(key), local_word(key + 4));
        lumi_store_shared_close(e->bus, opened);
        word(got, get(e, opened + 8, 4));
        word(got + 4, get(e, opened + 12, 4));
        if (same(key, got))
            break;
        lumi_store_shared_delete_key(e, store, local_word(key), local_word(key + 4));
    }
    for (i = 0; i < 4; ++i) {
        signature = get(e, e->bfs_name + i, 1);
        byte = get(e, start + i, 1);
        if (signature >= 128 || byte != signature) {
            bfs = 0;
            break;
        }
    }
    for (i = 0; i < 128; i += 4)
        if (get(e, start + i, 4) != 0xFFFFFFFFu) {
            blank = 0;
            break;
        }
    if (!blank && (!bfs || get(e, start + 4, 4) == 0xFFFFFFFFu || count(e, sector) == 0))
        erase(e, sector);
}

static void compact(const lumi_store_shared_env *e, uint32_t store, uint32_t from, uint32_t to)
{
    uint32_t rounds = count(e, from), round, entry, step, opened;
    uint8_t key[8];
    source r = {0, NULL}, payload = {0, NULL};
    for (round = 0; round < rounds; ++round) {
        entry = walk(e, base(from), from, 1);
        if (round != 0 || entry == 0) {
            step = 0;
            do {
                entry = walk(e, entry, from, 1);
            } while (++step <= round);
            if (entry == 0)
                continue;
        }
        key_of(e, entry, key);
        opened = lumi_store_shared_open(e, store, local_word(key), local_word(key + 4));
        if (opened == 0)
            continue;
        delete_entry(e, store, entry);
        r.address = opened;
        (void)write_entry(e, store, r, payload, to);
        lumi_store_shared_close(e->bus, opened);
        (void)walk(e, entry, from, 1);
    }
}

static void write_record(const lumi_store_shared_env *e, uint32_t store, uint8_t record[48], source payload)
{
    uint32_t entry, free_all, free_live, total = 0, need, old = 0, from = 0, sector, blanks;
    uint32_t low = local_word(record + 8), high = local_word(record + 12), length = local_word(record + 4);
    source r = {0, record}, name = {0, record + 27};
    uint8_t key[8];
    if ((local_word(record) == 0 && payload.local == NULL) || length == 0)
        return;
    word(key, low);
    word(key + 4, high);
    entry = find_key(e, key);
    if (entry != 0 && length_at(e, entry) == length)
        return;
    free_all = room(e, get(e, store + 0x604, 4), 1);
    free_live = room(e, get(e, store + 0x604, 4), 0);
    for (sector = 0; sector < 4; ++sector)
        total += room(e, sector, 0);
    need = length + HEADER_SIZE;
    if (record[44]) {
        uint32_t opened;
        from = get(e, store + 0x604, 4);
        opened = find_name(e, store, name);
        if (opened != 0) {
            word(record + 16, get(e, opened + 8, 4));
            word(record + 20, get(e, opened + 12, 4));
            record[44] = 0;
            lumi_store_shared_close(e->bus, opened);
        }
    }
    if (!record[44]) {
        word(key, local_word(record + 16));
        word(key + 4, local_word(record + 20));
        old = length_at(e, find_key(e, key)) + HEADER_SIZE;
        entry = find_key(e, key) - BASE;
        from = entry < 0x10000u ? entry >> 14 : 0xFFFFFFFFu;
        free_live = room(e, from, 0);
    }
    if (need > old + total - 0x8000u)
        return;
    if (!record[44]) {
        lumi_store_shared_delete_key(e, store, local_word(record + 16), local_word(record + 20));
        for (sector = 0; sector < 4; ++sector)
            clean_sector(e, store, sector);
    }
    if (free_all >= need) {
        (void)write_entry(e, store, r, payload, get(e, store + 0x604, 4));
        return;
    }
    if (need <= free_live) {
        sector = next_sector(e, store);
        put(e, store + 0x604, 4, sector);
        if (!write_entry(e, store, r, payload, sector) || from > 3)
            return;
        sector = get(e, store + 0x604, 4);
        if (sector > 3)
            return;
        free_all = room(e, sector, 1);
        if (free_all < SECTOR_SIZE - room(e, from, 0))
            return;
        compact(e, store, from, sector);
        erase(e, from);
        return;
    }
    blanks = 0;
    for (sector = 0; sector < 4; ++sector)
        if (get(e, base(sector), 1) == 255)
            ++blanks;
    if (blanks <= 2)
        return;
    sector = next_sector(e, store);
    put(e, store + 0x604, 4, sector);
    (void)write_entry(e, store, r, payload, sector);
}

void lumi_store_shared_write(const lumi_store_shared_env *e, uint32_t store, uint32_t at)
{
    uint8_t record[48];
    uint32_t i;
    source payload = {0, NULL};
    if (!ready(e))
        return;
    for (i = 0; i < 48; i += 4)
        word(record + i, get(e, at + i, 4));
    write_record(e, store, record, payload);
}

static void slot_name(const lumi_store_shared_env *e, uint8_t name[15], uint32_t slot)
{
    word(name, get(e, e->block_name, 4));
    word(name + 4, get(e, e->block_name + 4, 4));
    word(name + 8, get(e, e->block_name + 8, 4));
    {
        uint32_t value = get(e, e->block_name + 12, 2);
        name[12] = (uint8_t)value;
        name[13] = (uint8_t)(value >> 8);
    }
    name[14] = (uint8_t)get(e, e->block_name + 14, 1);
    name[13] = (uint8_t)(slot + '0');
}

void lumi_store_shared_load_block(const lumi_store_shared_env *e, uint32_t slot)
{
    uint8_t name[15];
    source query = {0, name};
    uint32_t config, store, record, data, records, i, index, id, at, offset;
    int32_t value, lower, upper;
    if (!ready(e) || e->config_singleton == NULL || e->store_singleton == NULL || e->ui == NULL)
        return;
    config = e->config_singleton(e->context);
    store = e->store_singleton(e->context);
    if (slot < 10) {
        slot_name(e, name, slot);
        record = find_name(e, store, query);
        if (record != 0) {
            data = get(e, record, 4);
            records = get(e, data + 1, 1);
            for (i = 0; i < records; ++i) {
                offset = 16u * i + 2;
                data = get(e, record, 4);
                id = get(e, data + offset, 1);
                if (!lumi_config_shared_find(e->bus, config, id, &index))
                    continue;
                data = get(e, record, 4) + offset;
                at = config + 20u * index;
                value = signed_word(get(e, data + 4, 4));
                put(e, at + 12, 4, (uint32_t)value);
                lower = signed_word(get(e, data + 8, 4));
                put(e, at + 4, 4, (uint32_t)lower);
                upper = signed_word(get(e, data + 12, 4));
                put(e, at + 8, 4, (uint32_t)upper);
                if (lower < value)
                    lower = value;
                put(e, at + 12, 4, (uint32_t)lower);
                if (upper < lower)
                    put(e, at + 12, 4, (uint32_t)upper);
            }
        }
    }
    e->ui(e->context);
}

void lumi_store_shared_save_block(const lumi_store_shared_env *e, uint32_t config,
                                  uint32_t store, uint32_t slot)
{
    uint8_t record[48], data[0x6B2], name[17], template_name[15], key[8] = {0};
    source payload = {0, data};
    uint32_t i, j, at, records = 0, id, lower, upper, value;
    if (!ready(e) || slot >= 10)
        return;
    /* The record is caller-local; its dirty padding is not written back to
     * the pool. The stock initializer's external source reads still occur. */
    for (i = 0; i < 48; ++i)
        record[i] = 0;
    value = get(e, e->null_tag, 2);
    (void)get(e, e->null_tag + 2, 1);
    (void)value;
    empty_name(e, name);
    record[24] = 'L';
    record[25] = 'F';
    record[26] = 'C';
    record[44] = 1;
    record[45] = 1;
    for (i = 0; i < sizeof data; ++i)
        data[i] = 0;
    slot_name(e, template_name, slot);
    for (i = 0, j = 0; i < 17; ++i) {
        record[27 + i] = template_name[j];
        if (template_name[j] != 0)
            ++j;
    }
    data[0] = (uint8_t)slot;
    for (at = config; at != config + 0x85C; at += 20) {
        value = get(e, at + 16, 1);
        if (value == 0) {
            id = get(e, at, 1);
            if (id > 2 && id != 9 && id != 40)
                continue;
        }
        if (records == 255 || 16u * records + 18 > sizeof data)
            continue;
        lower = get(e, at + 4, 4);
        upper = get(e, at + 8, 4);
        value = get(e, at + 12, 4);
        id = get(e, at, 1);
        word(data + 2 + 16u * records, id);
        word(data + 6 + 16u * records, value);
        word(data + 10 + 16u * records, lower);
        word(data + 14 + 16u * records, upper);
        data[1] = (uint8_t)++records;
    }
    value = 2 + 16u * records;
    for (i = 0; i < value; ++i)
        key[i & 7u] ^= data[i];
    word(record, 1); /* nonzero native-local payload, never a bus address */
    word(record + 4, value);
    for (i = 0; i < 8; ++i)
        record[8 + i] = key[i];
    write_record(e, store, record, payload);
}
