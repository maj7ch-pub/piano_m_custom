#include "lumi_store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SECTOR LUMI_STORE_SECTOR_SIZE

static uint8_t area[LUMI_STORE_SIZE];

typedef struct {
    uint32_t id;
    int32_t value, lower, upper;
} record;

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void erase(void)
{
    memset(area, 0xFF, sizeof area);
}

/* A BFS1 sector header; returns the first entry offset. */
static uint32_t format(unsigned int sector)
{
    uint8_t *base = area + sector * SECTOR;
    memcpy(base, "BFS1", 4);
    put32(base + 4, 1);
    return 8;
}

/* A stock-format entry at *offset in the sector, which then points past it. */
static uint8_t *add(unsigned int sector, uint32_t *offset, const char *name,
                    const uint8_t *data, uint32_t length, int live)
{
    uint8_t *entry = area + sector * SECTOR + *offset;
    uint32_t i;

    memcpy(entry, "LFC", 3);
    entry[3] = live ? 0xFF : 0x7F;
    put32(entry + 4, length);
    memset(entry + 8, 0, 8);
    for (i = 0; i < length; ++i)
        entry[8 + (i & 7)] ^= data[i];
    memset(entry + 0x10, 0, LUMI_STORE_NAME_SIZE);
    memcpy(entry + 0x10, name, strlen(name));
    memcpy(entry + 0x28, data, length);
    *offset += 0x28 + ((length + 3u) & ~3u);
    return entry;
}

static uint32_t block(uint8_t *out, unsigned int slot, const record *records, unsigned int count)
{
    unsigned int i;

    out[0] = (uint8_t)slot;
    out[1] = (uint8_t)count;
    for (i = 0; i < count; ++i) {
        uint8_t *at = out + 2 + 16 * i;
        put32(at, records[i].id);
        put32(at + 4, (uint32_t)records[i].value);
        put32(at + 8, (uint32_t)records[i].lower);
        put32(at + 12, (uint32_t)records[i].upper);
    }
    return 2 + 16 * count;
}

/* The device as the store's bus sees it: flash from 0x08000000 through sector 4,
 * read at address 0 too (boot flash), and the FLASH registers. CR starts locked;
 * KEY1 then KEY2 unlock it, and a CR write while locked is ignored. A store write
 * must be a program (PG set, CR unlocked) and lands as old & new; SER with STRT
 * erases sector SNB. Writes and address-0 reads are logged; whether a write to
 * address 0 programs boot flash is not established, so it is only logged.
 */
#define FLASH_BASE 0x08000000u
#define FLASH_SIZE 0x20000u /* sectors 0 to 4 */
#define STORE_AT (LUMI_STORE_BASE - FLASH_BASE)
#define FLASH_KEYR 0x40023C04u
#define FLASH_SR 0x40023C0Cu
#define FLASH_CR 0x40023C10u
#define KEY1 0x45670123u
#define KEY2 0xCDEF89ABu
#define CR_PG 0x1u
#define CR_SER 0x2u
#define CR_STRT 0x10000u
#define CR_LOCK 0x80000000u
#define PROGRAMMING 0x201u /* PG and PSIZE x32, as stock sets them */
#define LOG_SIZE 4096

typedef struct {
    char kind; /* 'r' or 'w' */
    uint32_t address, size, value, cr;
} bus_access;

static struct {
    uint8_t flash[FLASH_SIZE];
    uint32_t cr, keys;
    bus_access log[LOG_SIZE];
    unsigned int logged, traps, erases;
    uint32_t erased[8];
} device;

static uint8_t filler[16232];

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void note(char kind, uint32_t address, uint32_t size, uint32_t value)
{
    if (device.logged < LOG_SIZE) {
        bus_access *access = &device.log[device.logged];

        access->kind = kind;
        access->address = address;
        access->size = size;
        access->value = value;
        access->cr = device.cr;
    }
    ++device.logged;
}

static uint32_t model_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value = 0, at = address >= FLASH_BASE ? address - FLASH_BASE : address;
    unsigned int i;

    (void)context;
    if (address == FLASH_SR || address == FLASH_CR) {
        assert(size == 4);
        return address == FLASH_CR ? device.cr : 0; /* never busy */
    }
    assert((size == 1 || size == 4) && at + size <= FLASH_SIZE);
    for (i = 0; i < size; ++i)
        value |= (uint32_t)device.flash[at + i] << 8 * i;
    if (address < FLASH_SIZE)
        note('r', address, size, value);
    return value;
}

/* SNB 1 to 3: 16 KiB sectors; 4: the 64 KiB sector from 0x08010000. */
static void model_erase(uint32_t sector)
{
    assert(sector >= 1 && sector <= 4 && device.erases < 8);
    if (sector == 4)
        memset(device.flash + 0x10000u, 0xFF, 0x10000u);
    else
        memset(device.flash + sector * SECTOR, 0xFF, SECTOR);
    device.erased[device.erases++] = sector;
}

static void model_write(void *context, uint32_t address, uint32_t value)
{
    uint32_t at = address - FLASH_BASE;
    unsigned int i;

    (void)context;
    note('w', address, 4, value);
    if (address == FLASH_KEYR) {
        if (value == KEY2 && device.keys == 1)
            device.cr &= ~CR_LOCK;
        device.keys = value == KEY1;
    } else if (address == FLASH_CR) {
        if (device.cr & CR_LOCK)
            return;
        if ((value & CR_SER) && (value & CR_STRT))
            model_erase((value >> 3) & 0xFu);
        device.cr = value & ~CR_STRT;
    } else if (address >= FLASH_SIZE) {
        assert(address >= LUMI_STORE_BASE && at + 4 <= FLASH_SIZE && !(address & 3u));
        assert((device.cr & CR_PG) && !(device.cr & CR_LOCK));
        for (i = 0; i < 4; ++i)
            device.flash[at + i] &= (uint8_t)(value >> 8 * i);
    }
}

static void model_trap(void *context)
{
    (void)context;
    ++device.traps;
}

static const lumi_store_bus bus = {NULL, model_read, model_write, model_trap};

/* The device after a reset with area in the store sectors, then lumi_store_init. */
static void boot(lumi_store *store)
{
    uint32_t i;

    for (i = 0; i < STORE_AT; ++i)
        device.flash[i] = (uint8_t)(i * 7u + 1u);
    put32(device.flash, 0x20020000u); /* boot flash's initial SP: byte 3 has bit 7 clear */
    memcpy(device.flash + STORE_AT, area, sizeof area);
    memset(device.flash + STORE_AT + sizeof area, 0xFF, FLASH_SIZE - STORE_AT - sizeof area);
    device.cr = CR_LOCK;
    device.keys = 0;
    device.logged = device.traps = device.erases = 0;
    lumi_store_init(store, &bus);
}

/* Stock's boot load over area: init, boot erase, the table's defaults, then Block Config <slot>. */
static void boot_load(lumi_store *store, lumi_config_table *table, unsigned int slot)
{
    boot(store);
    lumi_store_boot_erase(store);
    lumi_config_table_reset(table);
    lumi_store_load_block(store, table, slot);
}

static const uint8_t *stored(unsigned int sector)
{
    return device.flash + STORE_AT + sector * SECTOR;
}

/* The n-th entry of a store sector, live or not, in chain order; NULL past the last. */
static const uint8_t *nth(unsigned int sector, unsigned int n)
{
    const uint8_t *base = stored(sector);
    uint32_t offset = 8;

    if (base[0] == 0xFF)
        return NULL;
    while (offset + 0x28 <= SECTOR && base[offset] != 0xFF) {
        if (n-- == 0)
            return base + offset;
        offset += 0x28 + ((get32(base + offset + 4) + 3u) & ~3u);
    }
    return NULL;
}

static void fill(uint8_t *data, unsigned int tag, uint32_t size)
{
    uint32_t i;

    for (i = 0; i < size; ++i)
        data[i] = (uint8_t)(tag * 7 + i);
}

/* A record as stock's callers make one: tag LFC, a name, data in a buffer. */
static void make(lumi_store *store, lumi_store_record *record, const char *name, const uint8_t *data,
                 uint32_t length)
{
    lumi_store_data source = {0, NULL};

    lumi_store_record_init(record);
    memcpy(record->tag, "LFC", 3);
    lumi_store_set_name(record->name, name);
    source.buffer = data;
    lumi_store_checksum(store, record, source, length);
}

/* An entry header as stock writes one; with data, its key and the data too. */
static void expect_written(const uint8_t *entry, const char *tag, uint8_t flags, const char *name,
                           const uint8_t *data, uint32_t length)
{
    uint8_t key[8] = {0};
    uint32_t i;

    assert(entry != NULL);
    assert(memcmp(entry, tag, 3) == 0 && entry[3] == flags && get32(entry + 4) == length);
    assert(strncmp((const char *)entry + 0x10, name, LUMI_STORE_NAME_SIZE) == 0);
    assert(get32(entry + 0x20) == 0 && get32(entry + 0x24) == 0xFFFFFFFFu);
    if (data == NULL)
        return;
    for (i = 0; i < length; ++i)
        key[i & 7] ^= data[i];
    assert(memcmp(entry + 8, key, 8) == 0 && memcmp(entry + 0x28, data, length) == 0);
}

/* A Block Config entry stock wrote for slot: flags 0xC7, its length from its count. */
static void expect_block(const uint8_t *entry, unsigned int slot)
{
    char name[] = "Block Config 0";

    assert(entry != NULL && entry[0x28] == slot);
    name[13] = (char)('0' + slot);
    expect_written(entry, "LFC", 0xC7, name, entry + 0x28, 2 + 16u * entry[0x29]);
}

static void expect_access(unsigned int at, char kind, uint32_t address, uint32_t value, uint32_t cr)
{
    assert(at < device.logged && at < LOG_SIZE);
    assert(device.log[at].kind == kind && device.log[at].address == address &&
           device.log[at].value == value && device.log[at].cr == cr);
}

static lumi_config_entry *setting(lumi_config_table *table, uint32_t id)
{
    int32_t index;

    assert(lumi_config_table_find(table, id, &index));
    return &table->entries[index];
}

static void expect(lumi_config_table *table, uint32_t id, int32_t value, int32_t lower, int32_t upper)
{
    const lumi_config_entry *entry = setting(table, id);

    assert(entry->value == value && entry->min == lower && entry->max == upper);
}

static void test_empty_store_gives_defaults(void)
{
    lumi_config_table table;
    lumi_keys_config config, defaults;
    lumi_chord_config chord, chord_defaults;
    lumi_store store;

    erase();
    boot_load(&store, &table, 0);
    assert(device.logged == 0);
    expect(&table, 1, 16, 1, 16);
    expect(&table, 9, 15, 1, 15);
    expect(&table, 40, 0, 0, 1);
    expect(&table, 6, 74, 0, 127);
    expect(&table, 22, 0, 0, 127);
    expect(&table, 27, 0, 0, 11);
    memset(&chord, 0x5a, sizeof chord);
    lumi_chord_config_defaults(&chord_defaults);
    assert(lumi_store_chord_config(&table, &chord) == LUMI_KEYS_OK);
    assert(memcmp(&chord, &chord_defaults, sizeof chord) == 0);
    lumi_keys_config_defaults(&defaults);
    defaults.board_variant = 11;
    defaults.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    memset(&config, 0, sizeof config);
    config.board_variant = 11;
    config.key_handler = LUMI_KEYS_HANDLER_APP_DEFAULT;
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK);
    assert(memcmp(&config, &defaults, sizeof config) == 0);
}

static void test_records_and_clamp(void)
{
    const record records[] = {
        {10, 100, 0, 127},  /* velocity sensitivity */
        {4, 12, -10, 10},   /* octave above its range */
        {5, -20, -11, 11},  /* transpose below its range */
        {13, 50, 100, 80},  /* lower above upper: the upper bound is applied last */
        {99, 5, 0, 9},      /* not in the table: skipped */
        {0x114, 2, 0, 3},   /* only the low byte is the id: mode 2 */
        {1, 4, 1, 16}, {9, 3, 1, 15}, {40, 1, 0, 1}, /* channel range end, MPE zone */
        {24, 7, 0, 127}, {22, 5, 0, 127}, {27, 14, 0, 11}, {6, 1, 0, 127}, /* chord router */
    };
    uint8_t data[2 + 16 * 13];
    lumi_config_table table;
    lumi_keys_config config;
    lumi_chord_config chord;
    lumi_store store;
    uint32_t offset;

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, records, 13), 1);
    boot_load(&store, &table, 0);
    expect(&table, 10, 100, 0, 127);
    expect(&table, 4, 10, -10, 10);
    expect(&table, 5, -11, -11, 11);
    expect(&table, 13, 80, 100, 80);
    expect(&table, 20, 2, 0, 3);
    expect(&table, 3, 48, 0, 96);
    lumi_keys_config_defaults(&config);
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK);
    assert(config.velocity_sensitivity == 100 && config.octave == 10 && config.transpose == -11);
    assert(config.pressure_sensitivity == 80 && config.pressure_sensitivity_max == 80);
    assert(config.glide == 0 && config.pressure == 0); /* mode 2: ids 116 and 117 */
    assert(config.channel_end == 4 && config.mpe_members == 3 && config.mpe_zone == 1);
    assert(lumi_store_chord_config(&table, &chord) == LUMI_KEYS_OK);
    assert(chord.chord == 7 && chord.scale == 5 && chord.key == 11 && chord.transpose == -11 &&
           chord.slide_cc == 1);

    boot_load(&store, &table, 1); /* another slot is another entry */
    expect(&table, 10, 64, 0, 127);
    lumi_store_load_block(&store, &table, 10);
    expect(&table, 10, 64, 0, 127);
}

static void test_full_width_chord_projection(void)
{
    const record records[] = {
        {24, INT32_MIN + 3, INT32_MIN, INT32_MAX},
        {22, INT32_MIN + 18, INT32_MIN, INT32_MAX},
        {27, -257, INT32_MIN, INT32_MAX},
        {5, INT32_MIN, INT32_MIN, INT32_MAX},
        {6, INT32_MAX, INT32_MIN, INT32_MAX},
    };
    uint8_t data[2 + 16 * 5];
    lumi_config_table table;
    lumi_chord_config chord;
    lumi_store store;
    uint32_t offset;
    unsigned int i;

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, records, 5), 1);
    boot_load(&store, &table, 0);
    assert(lumi_store_chord_config(&table, &chord) == LUMI_KEYS_OK);
    assert(chord.chord == INT32_MIN + 3 && chord.scale == INT32_MIN + 18);
    assert(chord.key == -257 && chord.transpose == INT32_MIN && chord.slide_cc == INT32_MAX);
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        table.entries[i].id = 255;
    assert(lumi_store_chord_config(&table, &chord) == LUMI_KEYS_OK);
    assert(chord.chord == 0 && chord.scale == 0 && chord.key == 0 && chord.transpose == 0 && chord.slide_cc == 0);
}

static void test_mode_index(void)
{
    const record capped[] = {{20, 7, 0, 9}}, wrapped[] = {{20, 257, 0, 300}};
    uint8_t data[2 + 16];
    lumi_config_table table;
    lumi_keys_config config;
    lumi_store store;
    uint32_t offset;

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, capped, 1), 1);
    boot_load(&store, &table, 0);
    lumi_keys_config_defaults(&config);
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK);
    assert(config.glide == 1 && config.pressure == 0); /* m = 3: ids 123 and 124 */

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, wrapped, 1), 1);
    boot_load(&store, &table, 0);
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK);
    assert(config.glide == 0 && config.pressure == 1); /* (uint8_t)257 = 1: ids 109 and 110 */
}

/* Boot erases a sector not headed BFS1; the lookup passes over deleted entries.
 * S1: it counts the live entries once and fetches them by index, so when its open
 * deletes an entry whose checksum fails it skips the next one. That load keeps
 * the defaults; the next load finds the entry.
 */
static void test_chain_rules(void)
{
    uint8_t data[4][2 + 16], *corrupt;
    lumi_config_table table;
    lumi_store store;
    uint32_t offset, foreign = 8;
    unsigned int i;

    for (i = 0; i < 4; ++i) {
        const record velocity = {10, (int32_t)(i + 1), 0, 127};
        block(data[i], 0, &velocity, 1);
    }
    erase();
    add(0, &foreign, "Block Config 0", data[0], sizeof data[0], 1);
    memcpy(area, "BFS0", 4);
    offset = format(2);
    add(2, &offset, "Other", data[0], sizeof data[0], 1);
    add(2, &offset, "Block Config 0", data[1], sizeof data[1], 0); /* deleted */
    corrupt = add(2, &offset, "Block Config 0", data[2], sizeof data[2], 1);
    corrupt[0x28 + 6] ^= 1;
    add(2, &offset, "Block Config 0", data[3], sizeof data[3], 1);
    boot_load(&store, &table, 0);
    assert(device.erases == 1 && device.erased[0] == 1 && stored(0)[0] == 0xFF);
    assert(nth(2, 2)[3] == 0x7F && nth(2, 3)[3] == 0xFF);
    expect(&table, 10, 64, 0, 127);
    lumi_store_load_block(&store, &table, 0);
    expect(&table, 10, 4, 0, 127);
}

static void test_checksum_names_the_entry(void)
{
    const record velocity = {10, 100, 0, 127};
    uint8_t named[2 + 16], first[2 + 16];
    lumi_config_table table;
    lumi_keys_config config;
    lumi_keys engine;
    lumi_store store;
    const float reference[3] = {0, 0, 0};
    uint32_t offset;

    block(named, 0, &velocity, 1);
    memcpy(first, named, sizeof first);
    first[2] = named[10]; /* bytes 2 and 10 share a checksum byte: same checksum, other data */
    first[10] = named[2];
    erase();
    offset = format(0);
    add(0, &offset, "Other", first, sizeof first, 1);
    add(0, &offset, "Block Config 0", named, sizeof named, 1);
    boot_load(&store, &table, 0);
    assert(store.record[0].data.address == LUMI_STORE_BASE + 8 + 0x28 &&
           store.record[0].length == sizeof first);
    expect(&table, 0, 100, 10, 127); /* the first entry's record: id 0, lower 10 */
    expect(&table, 10, 64, 0, 127);
    lumi_keys_config_defaults(&config);
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK && config.channel == 100);
    assert(lumi_keys_init(&engine, &config, reference) == LUMI_KEYS_INVALID);
}

/* Every lane of the XOR-8 sum, for lengths past the 64 bytes a vectorized sum got
 * wrong, over a buffer and over the bus; an open fails, and deletes, on any of the
 * last 8 bytes changed.
 */
static void test_checksum_lanes(void)
{
    static const uint32_t opened[] = {0, 1, 7, 8, 9, 63, 64, 65, 300};
    static uint8_t data[300];
    lumi_store_data buffer = {0, NULL}, flash = {LUMI_STORE_BASE + 8 + 0x28, NULL};
    lumi_store_record r;
    lumi_store store;
    uint32_t length, offset, i, k;
    const uint8_t *added;

    for (i = 0; i < sizeof data; ++i)
        data[i] = (uint8_t)(i * 37u + 11u);
    buffer.buffer = data;
    for (length = 0; length <= sizeof data; ++length) {
        erase();
        offset = format(0);
        added = add(0, &offset, "Block Config 0", data, length, 1);
        boot(&store);
        lumi_store_record_init(&r);
        lumi_store_checksum(&store, &r, buffer, length);
        assert(memcmp(r.key, added + 8, 8) == 0 && r.length == length);
        lumi_store_record_init(&r);
        lumi_store_checksum(&store, &r, flash, length);
        assert(memcmp(r.key, added + 8, 8) == 0);
    }
    for (k = 0; k < sizeof opened / sizeof opened[0]; ++k) {
        erase();
        offset = format(0);
        added = add(0, &offset, "Block Config 0", data, opened[k], 1);
        boot(&store);
        assert(lumi_store_open(&store, added + 8) != NULL);
        for (i = 0; i < 8 && i < opened[k]; ++i) {
            boot(&store);
            device.flash[STORE_AT + 8 + 0x28 + opened[k] - 1 - i] ^= 0x10;
            assert(lumi_store_open(&store, added + 8) == NULL && nth(0, 0)[3] == 0x7F);
        }
    }
}

static void test_bounds(void)
{
    const record records[] = {{10, 90, 0, 127}, {3, 12, 0, 96}, {41, 5, 1, 12}};
    const record wide = {10, 300, 0, 1000}, chord = {24, 15, 0, 127};
    uint8_t data[2 + 16 * 3];
    lumi_config_table table;
    lumi_keys_config config, before;
    lumi_keys engine;
    lumi_store store;
    const float reference[3] = {0, 0, 0};
    uint32_t offset;
    uint8_t *entry;

    /* Count 3, room for 2: record 3 starts in the padding, id 0xFF, not in the table. */
    erase();
    offset = format(1);
    block(data, 0, records, 3);
    add(1, &offset, "Block Config 0", data, 2 + 16 * 2, 1);
    boot_load(&store, &table, 0);
    expect(&table, 10, 90, 0, 127);
    expect(&table, 3, 12, 0, 96);
    expect(&table, 41, 1, 1, 12);

    /* Data running past the sector: the checksum reads on into the next and fails. */
    erase();
    offset = format(1);
    entry = add(1, &offset, "Block Config 0", data, block(data, 0, records, 3), 1);
    put32(entry + 4, SECTOR - 8);
    boot_load(&store, &table, 0);
    expect(&table, 10, 64, 0, 127);
    assert(nth(1, 0)[3] == 0x7F);

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, &wide, 1), 1);
    boot_load(&store, &table, 0);
    lumi_keys_config_defaults(&config);
    before = config;
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_INVALID);
    assert(memcmp(&config, &before, sizeof config) == 0);

    erase();
    offset = format(0);
    add(0, &offset, "Block Config 0", data, block(data, 0, &chord, 1), 1);
    boot_load(&store, &table, 0);
    assert(lumi_store_keys_config(&table, &config) == LUMI_KEYS_OK && config.chord == 15);
    assert(lumi_keys_init(&engine, &config, reference) == LUMI_KEYS_UNSUPPORTED); /* stock reads other data */

    /* A deleted entry reaching the last word of the last sector: the walk reads
     * the next header past the store, whose length steps out of the sector.
     */
    erase();
    offset = format(3);
    entry = area + 3 * SECTOR + offset;
    memcpy(entry, "LFC", 3);
    entry[3] = 0x7F;
    put32(entry + 4, SECTOR - 4 - offset - 0x28);
    area[4 * SECTOR - 4] = 0;
    area[4 * SECTOR - 1] = 0;
    boot_load(&store, &table, 0);
    expect(&table, 10, 64, 0, 127);
    assert(device.logged == 0 && device.traps == 0);
}

/* Probe D (probe A with E0 flagged 0xC7): Block Config 3 saved over its entry in
 * a full sector with dead space goes to the next sector, the live entries follow
 * and the full sector is erased. Round i of the compaction moves the live entry
 * the walk reaches i + 1 steps on: E0, E3, E5, E1, none, E2. E4 is lost and the
 * copies are flagged 0x87.
 */
static void test_compaction(void)
{
    static const unsigned int moved[] = {0, 3, 5, 1, 2};
    static uint8_t data[6][100];
    const record velocity = {10, 5, 0, 127};
    uint8_t old[2 + 16], *first;
    char name[3] = "E0";
    lumi_config_table table;
    lumi_store store;
    uint32_t offset, i;

    for (i = 0; i < 6; ++i)
        fill(data[i], i + 1, sizeof data[i]);
    fill(filler, 40, sizeof filler);
    erase();
    offset = format(0);
    first = add(0, &offset, "E0", data[0], 100, 1);
    add(0, &offset, "dead", filler, 5100, 0);
    add(0, &offset, "E1", data[1], 100, 1);
    add(0, &offset, "E2", data[2], 100, 1);
    add(0, &offset, "dead", filler, 5100, 0);
    add(0, &offset, "E3", data[3], 100, 1);
    add(0, &offset, "Block Config 3", old, block(old, 0, &velocity, 1), 1);
    add(0, &offset, "E4", data[4], 100, 1);
    add(0, &offset, "dead", filler, 5096, 0);
    add(0, &offset, "E5", data[5], 100, 1);
    first[3] = 0xC7;
    lumi_config_table_reset(&table);
    boot(&store);
    lumi_store_save_block(&store, &table, 3);
    for (i = 0; i < SECTOR; ++i)
        assert(stored(0)[i] == 0xFF);
    assert(device.erases == 1 && device.erased[0] == 1);
    assert(memcmp(stored(1), "BFS1", 4) == 0 && get32(stored(1) + 4) == 1);
    assert(store.active == 1 && store.counter == 1);
    expect_block(nth(1, 0), 3);
    for (i = 0; i < 5; ++i) {
        name[1] = (char)('0' + moved[i]);
        expect_written(nth(1, i + 1), "LFC", 0x87, name, data[moved[i]], 100);
    }
    assert(nth(1, 6) == NULL);
}

/* Probe B: the factory reset counts the live entries once, then deletes by live
 * index, so it deletes every other one. A delete programs the flags byte alone:
 * one word at the entry, 0xFF around it.
 */
static void test_delete_all(void)
{
    uint8_t data[6][64];
    char name[3] = "A0";
    lumi_store store;
    uint32_t offset, i;

    erase();
    offset = format(0);
    for (i = 0; i < 6; ++i) {
        fill(data[i], i + 1, sizeof data[i]);
        name[1] = (char)('0' + i);
        add(0, &offset, name, data[i], sizeof data[i], 1);
    }
    boot(&store);
    lumi_store_delete_all(&store);
    for (i = 0; i < 6; ++i)
        assert(nth(0, i)[3] == (i & 1 ? 0xFF : 0x7F));
    assert(nth(0, 6) == NULL && device.erases == 0);
    expect_access(0, 'w', FLASH_KEYR, KEY1, CR_LOCK);
    expect_access(1, 'w', FLASH_KEYR, KEY2, CR_LOCK);
    expect_access(2, 'w', FLASH_CR, CR_PG, 0);
    expect_access(3, 'w', FLASH_CR, PROGRAMMING, CR_PG);
    expect_access(4, 'w', FLASH_CR, PROGRAMMING, PROGRAMMING);
    expect_access(5, 'w', LUMI_STORE_BASE + 8, 0x7FFFFFFFu, PROGRAMMING);
    expect_access(6, 'w', FLASH_CR, CR_LOCK | PROGRAMMING, PROGRAMMING);
    assert(device.logged == 21);
}

/* Probe C: in the save's cleanup an entry fails its checksum, so the open
 * deletes it and returns no record, which stock uses as a record at address 0:
 * it writes 0 to its data and length (PG still set, CR locked) and reads its key
 * at 8 and 0xC. The record the open claimed stays claimed.
 */
static void test_failed_open(void)
{
    const record velocity = {10, 5, 0, 127};
    uint8_t data[2][100], old[2 + 16], *bad;
    lumi_config_table table;
    lumi_store store;
    unsigned int k, i;
    uint32_t offset;

    fill(data[0], 1, sizeof data[0]);
    fill(data[1], 2, sizeof data[1]);
    erase();
    offset = format(0);
    bad = add(0, &offset, "E0", data[0], 100, 1);
    bad[0x28] ^= 1;
    add(0, &offset, "Block Config 3", old, block(old, 0, &velocity, 1), 1);
    add(0, &offset, "E1", data[1], 100, 1);
    lumi_config_table_reset(&table);
    boot(&store);
    lumi_store_save_block(&store, &table, 3);
    assert(nth(0, 0)[3] == 0x7F && nth(0, 1)[3] == 0x7F && nth(0, 2)[3] == 0xFF);
    expect_block(nth(0, 3), 3);
    assert(device.erases == 0 && device.logged <= LOG_SIZE);
    for (k = 0; k < device.logged && device.log[k].address >= FLASH_SIZE; ++k)
        ;
    expect_access(k, 'w', 0, 0, CR_LOCK | PROGRAMMING);
    expect_access(k + 1, 'w', 4, 0, CR_LOCK | PROGRAMMING);
    expect_access(k + 2, 'r', 8, get32(device.flash + 8), CR_LOCK | PROGRAMMING);
    expect_access(k + 3, 'r', 0xC, get32(device.flash + 0xC), CR_LOCK | PROGRAMMING);
    for (i = k + 4; i < device.logged; ++i)
        assert(device.log[i].address >= FLASH_SIZE);
    assert(get32(device.flash) == 0x20020000u && get32(device.flash + 4) != 0);
    assert(store.record[0].data.address == LUMI_STORE_BASE + 8 + 0x28 &&
           store.record[0].data.buffer == NULL);
    for (i = 1; i < LUMI_STORE_RECORDS; ++i)
        assert(store.record[i].data.address == 0 && store.record[i].data.buffer == NULL);
}

/* S2: the record count is not checked against the entry length. Record 3 here
 * starts in the entry's padding and reads the erased flash after it. The record
 * the load opens is never closed: each load claims another.
 */
static void test_block_load(void)
{
    const record records[] = {{10, 100, 0, 127}, {13, 50, 100, 80}};
    uint8_t data[2 + 16 * 2], *entry;
    lumi_config_table table;
    lumi_store store;
    uint32_t offset;

    block(data, 0, records, 2);
    data[1] = 3;
    erase();
    offset = format(0);
    entry = add(0, &offset, "Block Config 0", data, sizeof data, 1);
    entry[0x28 + sizeof data] = 41; /* the padding: record 3's id */
    boot_load(&store, &table, 0);
    expect(&table, 10, 100, 0, 127);
    expect(&table, 13, 80, 100, 80);
    expect(&table, 41, -1, -1, -1);
    assert(store.record[0].data.address == LUMI_STORE_BASE + 8 + 0x28);
    lumi_store_load_block(&store, &table, 0);
    assert(store.record[1].data.address == LUMI_STORE_BASE + 8 + 0x28);
}

/* Saved and loaded again, an entry stock always saves (id 1) comes back, and
 * every range is as saved.
 */
static void test_block_round_trip(void)
{
    lumi_config_table saved, loaded;
    lumi_config_entry *one;
    lumi_store store;
    unsigned int i;

    erase();
    boot(&store);
    lumi_config_table_reset(&saved);
    one = setting(&saved, 1);
    one->value = 5;
    one->min = 2;
    one->max = 12;
    lumi_store_save_block(&store, &saved, 2);
    expect_block(nth(0, 0), 2);
    assert(get32(stored(0) + 4) == 1 && nth(0, 1) == NULL);
    lumi_config_table_reset(&loaded);
    lumi_store_load_block(&store, &loaded, 2);
    expect(&loaded, 1, 5, 2, 12);
    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        assert(loaded.entries[i].min == saved.entries[i].min && loaded.entries[i].max == saved.entries[i].max);
}

/* The program is saved as littlefoot_v1, tag LFF. Saved again unchanged, the
 * writer returns before any write. Changed, the old entry is deleted; the
 * cleanup then erases the sector, which has no live entry left, and the write
 * marks it anew.
 */
static void test_program_save(void)
{
    uint8_t program[2][100];
    lumi_store_data source = {0, NULL};
    lumi_store store;
    unsigned int i;

    fill(program[0], 1, sizeof program[0]);
    fill(program[1], 2, sizeof program[1]);
    erase();
    boot(&store);
    source.buffer = program[0];
    lumi_store_save_program(&store, source, 100);
    expect_written(nth(0, 0), "LFF", 0x87, "littlefoot_v1", program[0], 100);
    device.logged = 0;
    lumi_store_save_program(&store, source, 100);
    assert(device.logged == 0);
    source.buffer = program[1];
    lumi_store_save_program(&store, source, 100);
    assert(device.erases == 1 && device.erased[0] == 1);
    assert(get32(stored(0) + 4) == 2 && store.counter == 2);
    expect_written(nth(0, 0), "LFF", 0x87, "littlefoot_v1", program[1], 100);
    assert(nth(0, 1) == NULL);
    for (i = 0; i < LUMI_STORE_RECORDS; ++i)
        assert(store.record[i].data.address == 0 && store.record[i].data.buffer == NULL);
}

/* Stock refuses a program whose end passes 0x08013FFF, so one reaching the
 * store's last byte: an entry that exactly fills sector 3 gets its header and
 * no data. In sector 2 the same entry is written whole.
 */
static void test_program_end(void)
{
    uint8_t data[64];
    lumi_store_record r;
    lumi_store store;
    const uint8_t *entry;
    unsigned int sector, i;
    uint32_t offset;

    fill(data, 3, sizeof data);
    fill(filler, 9, sizeof filler);
    for (sector = 2; sector < 4; ++sector) {
        erase();
        offset = format(sector);
        add(sector, &offset, "filler", filler, sizeof filler, 1); /* leaves 0x28 + 64 */
        boot(&store);
        assert(store.active == sector);
        make(&store, &r, "X", data, sizeof data);
        lumi_store_write(&store, &r);
        entry = nth(sector, 1);
        assert(entry == stored(sector) + SECTOR - 0x28 - sizeof data);
        expect_written(entry, "LFC", 0x87, "X", sector == 2 ? data : NULL, sizeof data);
        assert(memcmp(entry + 8, r.key, 8) == 0);
        for (i = 0; sector == 3 && i < sizeof data; ++i)
            assert(entry[0x28 + i] == 0xFF);
    }
}

/* Every sector nearly full: old + total free - 0x8000 wraps (stock compares
 * unsigned), so the save goes on and deletes the entry it replaces; then no
 * sector has room and fewer than three are blank, so nothing is written.
 */
static void test_full_store(void)
{
    static uint8_t data[0x200];
    uint8_t x[16];
    lumi_store_record r;
    lumi_store store;
    unsigned int sector;
    uint32_t offset;

    fill(x, 4, sizeof x);
    fill(data, 5, sizeof data);
    erase();
    for (sector = 0; sector < 4; ++sector) {
        offset = format(sector);
        if (sector == 0)
            add(0, &offset, "X", x, sizeof x, 1);
        fill(filler, 10 + sector, sizeof filler);
        add(sector, &offset, "filler", filler, SECTOR - 0x100 - offset - 0x28, 1); /* 0x100 left */
    }
    boot(&store);
    assert(store.active == 3);
    make(&store, &r, "X", data, sizeof data);
    lumi_store_write(&store, &r);
    assert(nth(0, 0)[3] == 0x7F && nth(0, 2) == NULL && device.erases == 0);
    for (sector = 1; sector < 4; ++sector)
        assert(nth(sector, 1) == NULL);
}

/* A save that fits no sector's free space opens the next blank sector, but only
 * while three are blank; otherwise nothing is written. The marker counter is 0
 * after every init, so the new sector is marked 1.
 */
static void test_new_sector(void)
{
    static uint8_t data[0x200];
    lumi_store_record r;
    lumi_store store;
    uint32_t offset;

    fill(data, 6, sizeof data);
    fill(filler, 11, sizeof filler);
    erase();
    offset = format(0);
    put32(area + 4, 5);
    add(0, &offset, "filler", filler, SECTOR - 0x100 - offset - 0x28, 1);
    boot(&store);
    make(&store, &r, "Y", data, sizeof data);
    lumi_store_write(&store, &r);
    assert(store.active == 1 && store.counter == 1);
    assert(memcmp(stored(1), "BFS1", 4) == 0 && get32(stored(1) + 4) == 1);
    expect_written(nth(1, 0), "LFC", 0x87, "Y", data, sizeof data);

    format(3);
    put32(area + 3 * SECTOR + 4, 0); /* headed; init passes over marker 0 */
    boot(&store);
    assert(store.active == 0);
    lumi_store_write(&store, &r);
    assert(device.logged == 0 && stored(1)[0] == 0xFF && nth(3, 0) == NULL);
}

/* Boot erases each sector that is not blank (its first 32 words) and not headed
 * BFS1: the keys, then one CR write each for SER, clearing SNB, SNB and STRT,
 * and LOCK last.
 */
static void test_boot_erase(void)
{
    lumi_store store;
    unsigned int i;

    erase();
    format(0);
    memcpy(area + 2 * SECTOR, "BFS0", 4);
    area[3 * SECTOR + 0x80] = 0; /* past the first 32 words: blank to stock */
    boot(&store);
    lumi_store_boot_erase(&store);
    expect_access(0, 'w', FLASH_KEYR, KEY1, CR_LOCK);
    expect_access(1, 'w', FLASH_KEYR, KEY2, CR_LOCK);
    expect_access(2, 'w', FLASH_CR, CR_SER, 0);
    expect_access(3, 'w', FLASH_CR, CR_SER, CR_SER);
    expect_access(4, 'w', FLASH_CR, (3u << 3) | CR_SER, CR_SER);
    expect_access(5, 'w', FLASH_CR, CR_STRT | (3u << 3) | CR_SER, (3u << 3) | CR_SER);
    expect_access(6, 'w', FLASH_CR, CR_LOCK | (3u << 3) | CR_SER, (3u << 3) | CR_SER);
    assert(device.logged == 7 && device.erases == 1 && device.erased[0] == 3);
    for (i = 0; i < SECTOR; ++i)
        assert(stored(2)[i] == 0xFF);
    assert(memcmp(stored(0), "BFS1", 4) == 0 && stored(3)[0x80] == 0);
}

/* An entry length that wraps the walk's step to address 0: the live walk reads
 * address 3 (boot flash, bit 7 clear) and reaches stock's udf. Native then
 * reports no entry.
 */
static void test_walk_trap(void)
{
    uint8_t none[4] = {0};
    lumi_store store;
    uint8_t *entry;
    uint32_t offset;

    erase();
    offset = format(0);
    entry = add(0, &offset, "wrap", none, 0, 0);
    put32(entry + 4, 0u - (LUMI_STORE_BASE + 8) - 0x28);
    boot(&store);
    assert(lumi_store_find_name(&store, "wrap") == NULL && device.traps == 1);
    assert(device.logged == 1 && device.log[0].kind == 'r' && device.log[0].address == 3 &&
           device.log[0].size == 1);
}

int main(void)
{
    test_empty_store_gives_defaults();
    test_records_and_clamp();
    test_full_width_chord_projection();
    test_mode_index();
    test_chain_rules();
    test_checksum_names_the_entry();
    test_checksum_lanes();
    test_bounds();
    test_compaction();
    test_delete_all();
    test_failed_open();
    test_block_load();
    test_block_round_trip();
    test_program_save();
    test_program_end();
    test_full_store();
    test_new_sector();
    test_boot_erase();
    test_walk_trap();
    puts("lumi_store: boot load, chain rules and S1, checksum lanes, bounds, engine config;\n"
         "  compaction, reset, failed open, S2, leaks, saves, program end, full store,\n"
         "  new sector, boot erase and walk trap passed");
    return 0;
}
