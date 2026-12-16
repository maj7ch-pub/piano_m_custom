/* The settings store's fixes of stock's bugs (docs/fixes/store.md), built with the fixes on.
 * The store is here twice: the linked one with the fixes ("fixed"), and a copy of the same
 * source with every store switch off ("stock": the replica's logic). Both work on one flash
 * model, so each fix shows the faulty input's new result beside stock's, a well-formed
 * neighbour that keeps stock's, and that either logic reads what the other wrote: the
 * format on flash is stock's. The model can cut the power after any number of word programs
 * and erases; the next boot is then read with both logics.
 */
#define LUMI_FIX_S1 0
#define LUMI_FIX_S2 0
#define LUMI_FIX_S6 0
#define LUMI_FIX_S7 0
#define LUMI_FIX_S8 0
#define LUMI_FIX_S9 0
#define LUMI_FIX_S11 0
#define LUMI_FIX_S12 0
#define LUMI_FIX_S13 0
#define LUMI_FIX_S16 0
#define LUMI_FIX_S17 0
#define LUMI_FIX_STORE_GUARD 0
#define LUMI_FIX_STORE_KEEP 0
#define LUMI_FIX_STORE_CONFIG 0
#include "fix_store_copy.h"

#include "lumi_keys.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ---- the two logics ---- */

typedef struct {
    void (*init)(lumi_store *, const lumi_store_bus *);
    void (*boot_erase)(lumi_store *);
    void (*checksum)(lumi_store *, lumi_store_record *, lumi_store_data, uint32_t);
    lumi_store_record *(*find)(lumi_store *, const char *);
    void (*delete_key)(lumi_store *, const uint8_t key[8]);
    void (*write)(lumi_store *, const lumi_store_record *);
    void (*load_block)(lumi_store *, lumi_config_table *, unsigned int);
    void (*save_block)(lumi_store *, const lumi_config_table *, unsigned int);
    void (*delete_all)(lumi_store *);
    int (*keys_config)(const lumi_config_table *, lumi_keys_config *);
} logic;

static const logic fixed = {lumi_store_init, lumi_store_boot_erase, lumi_store_checksum, lumi_store_find_name,
                            lumi_store_delete_key, lumi_store_write, lumi_store_load_block, lumi_store_save_block,
                            lumi_store_delete_all, lumi_store_keys_config};
static const logic stock = {stock_init, stock_boot_erase, stock_checksum, stock_find_name, stock_delete_key,
                            stock_write, stock_load_block, stock_save_block, stock_delete_all, stock_keys_config};

/* ---- the device ----
 * Flash from 0x08000000 through flash sector 4, read at address 0 too, and the FLASH
 * registers, as tests/test_lumi_store.c has them. Each word program and each erase is one
 * operation; from operation `cut` on they no longer land (the power is gone), while the
 * registers still answer so that the code runs to its end. Counted: writes that are neither
 * a program inside the store nor a register write (strays), reads outside the store (far)
 * and the walk's traps.
 */
#define FLASH_BASE 0x08000000u
#define FLASH_SIZE 0x20000u
#define STORE_AT (LUMI_STORE_BASE - FLASH_BASE)
#define SECTOR LUMI_STORE_SECTOR_SIZE
#define NEVER 0xFFFFFFFFu

static struct {
    uint8_t flash[FLASH_SIZE];
    uint32_t cr, keys;
    unsigned int ops, cut, traps, strays, far;
} dev;

static uint32_t m_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value = 0, at = address >= FLASH_BASE ? address - FLASH_BASE : address;
    unsigned int i;

    (void)context;
    if (address == FLASH_SR)
        return 0; /* never busy */
    if (address == FLASH_CR)
        return dev.cr;
    if (address - LUMI_STORE_BASE >= LUMI_STORE_SIZE || size > LUMI_STORE_SIZE - (address - LUMI_STORE_BASE))
        ++dev.far;
    for (i = 0; i < size; ++i)
        value |= (uint32_t)(at + i < FLASH_SIZE ? dev.flash[at + i] : 0xFF) << 8 * i;
    return value;
}

/* SNB 1 to 3: 16 KiB sectors; 4: the 64 KiB sector from 0x08010000. */
static void m_erase(uint32_t snb)
{
    if (snb < 1 || snb > 4) {
        ++dev.strays;
        return;
    }
    if (dev.ops++ >= dev.cut)
        return;
    if (snb == 4)
        memset(dev.flash + 0x10000u, 0xFF, 0x10000u);
    else
        memset(dev.flash + snb * SECTOR, 0xFF, SECTOR);
}

static void m_write(void *context, uint32_t address, uint32_t value)
{
    unsigned int i;

    (void)context;
    if (address == FLASH_KEYR) {
        if (value == 0xCDEF89ABu && dev.keys == 1)
            dev.cr &= ~CR_LOCK;
        dev.keys = value == 0x45670123u;
    } else if (address == FLASH_CR) {
        if (dev.cr & CR_LOCK)
            return;
        if ((value & CR_SER) && (value & CR_STRT))
            m_erase((value >> 3) & 0xFu);
        dev.cr = value & ~CR_STRT;
    } else if (address - LUMI_STORE_BASE < LUMI_STORE_SIZE && !(address & 3u) && (dev.cr & CR_PG) &&
               !(dev.cr & CR_LOCK)) {
        if (dev.ops++ >= dev.cut)
            return;
        for (i = 0; i < 4; ++i)
            dev.flash[address - FLASH_BASE + i] &= (uint8_t)(value >> 8 * i);
    } else {
        ++dev.strays;
    }
}

static void m_trap(void *context)
{
    (void)context;
    ++dev.traps;
}

static const lumi_store_bus tbus = {NULL, m_read, m_write, m_trap};

/* All of the store erased. */
static void wipe(void)
{
    uint32_t i;

    for (i = 0; i < STORE_AT; ++i)
        dev.flash[i] = (uint8_t)(i * 7u + 1u);
    put32(dev.flash, 0x20020000u);
    memset(dev.flash + STORE_AT, 0xFF, FLASH_SIZE - STORE_AT);
}

/* A reset: the flash as it is, stock's init and boot erase. */
static void power(const logic *l, lumi_store *s)
{
    dev.cr = CR_LOCK;
    dev.keys = 0;
    dev.ops = dev.traps = dev.strays = dev.far = 0;
    dev.cut = NEVER;
    l->init(s, &tbus);
    l->boot_erase(s);
}

/* The fixed logic has written and read nothing outside the store. */
static void tidy(void)
{
    assert(dev.traps == 0 && dev.strays == 0 && dev.far == 0);
}

static uint8_t *sector_at(unsigned int sector)
{
    return dev.flash + STORE_AT + sector * SECTOR;
}

/* ---- values ---- */

typedef struct {
    uint32_t seed;
    long length; /* -1: no entry */
} value;

static const value nothing = {0, -1};

static void pattern(uint8_t *data, value v)
{
    uint32_t x = v.seed * 2654435761u + 1u;
    long i;

    for (i = 0; i < v.length; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        data[i] = (uint8_t)(x >> 11);
    }
}

/* A BFS1 sector header; returns the first entry's offset. */
static uint32_t headed_with(unsigned int sector, uint32_t marker)
{
    memcpy(sector_at(sector), "BFS1", 4);
    put32(sector_at(sector) + 4, marker);
    return 8;
}

/* A stock-format entry at *offset in the sector, which then points past it. */
static uint8_t *put_bytes(unsigned int sector, uint32_t *offset, const char *name, const uint8_t *data,
                          uint32_t length, int live)
{
    uint8_t *entry = sector_at(sector) + *offset;
    uint32_t i;

    memcpy(entry, "LFC", 3);
    entry[3] = live ? 0x87 : 0x07;
    put32(entry + 4, length);
    memset(entry + 8, 0, 8);
    for (i = 0; i < length; ++i)
        entry[8 + (i & 7)] ^= data[i];
    memset(entry + 0x10, 0, LUMI_STORE_NAME_SIZE);
    memcpy(entry + 0x10, name, strlen(name));
    put32(entry + 0x20, 0);
    memcpy(entry + 0x28, data, length);
    *offset += 0x28 + ((length + 3u) & ~3u);
    return entry;
}

static uint8_t *put(unsigned int sector, uint32_t *offset, const char *name, value v, int live)
{
    static uint8_t data[SECTOR];

    pattern(data, v);
    return put_bytes(sector, offset, name, data, (uint32_t)v.length, live);
}

/* A live entry that fills the sector from *offset up to `rest` bytes from its end. */
static void put_up_to(unsigned int sector, uint32_t *offset, const char *name, uint32_t rest, int live)
{
    value v = {900 + sector, 0};

    v.length = (long)(SECTOR - rest - *offset - 0x28);
    put(sector, offset, name, v, live);
}

/* The store's flash set aside and put back, to run one layout with both logics. */
static uint8_t shelf[FLASH_SIZE];

static void keep(void)
{
    memcpy(shelf, dev.flash, sizeof shelf);
}

static void back(void)
{
    memcpy(dev.flash, shelf, sizeof shelf);
}

static int all_free(const lumi_store *s)
{
    unsigned int i;

    for (i = 0; i < LUMI_STORE_RECORDS; ++i)
        if (s->record[i].data.address != 0 || s->record[i].data.buffer != NULL)
            return 0;
    return 1;
}

static int erased(unsigned int sector)
{
    uint32_t i;

    for (i = 0; i < SECTOR; ++i)
        if (sector_at(sector)[i] != 0xFF)
            return 0;
    return 1;
}

/* A save as stock's callers make one: tag LFC, a name, the value's bytes in a buffer. */
static void save(const logic *l, lumi_store *s, const char *name, value v)
{
    static uint8_t data[SECTOR];
    lumi_store_data source = {0, NULL};
    lumi_store_record r;

    pattern(data, v);
    source.buffer = data;
    lumi_store_record_init(&r);
    memcpy(r.tag, "LFC", 3);
    lumi_store_set_name(r.name, name);
    l->checksum(s, &r, source, (uint32_t)v.length);
    l->write(s, &r);
}

static void drop(const logic *l, lumi_store *s, const char *name)
{
    lumi_store_record *r = l->find(s, name);

    if (r != NULL) {
        l->delete_key(s, r->key);
        lumi_store_close(r);
    }
}

/* What a boot finds under a name. */
typedef struct {
    long length; /* -1: nothing */
    uint8_t data[SECTOR];
} found;

/* A boot with this logic and its lookup of the name; with boots above 1, the last of so many
 * boots one after the other. What the boots themselves write (a corrupt entry's delete) is
 * undone, and the counters are left as they were; the fixed logic must leave them alone.
 */
static void lookup_after(const logic *l, const char *name, found *f, unsigned int boots)
{
    static uint8_t kept[sizeof dev.flash];
    unsigned int ops = dev.ops, cut = dev.cut, traps = dev.traps, strays = dev.strays, far = dev.far;
    uint32_t cr = dev.cr, keys = dev.keys;
    lumi_store_record *r;
    int written = 0;
    lumi_store s;

    memcpy(kept, dev.flash, sizeof kept);
    do {
        power(l, &s);
        r = l->find(&s, name);
        written |= dev.ops != 0;
    } while (--boots != 0);
    f->length = -1;
    if (r != NULL && r->data.address - LUMI_STORE_BASE < LUMI_STORE_SIZE &&
        r->length <= LUMI_STORE_BASE + LUMI_STORE_SIZE - r->data.address && r->length <= SECTOR) {
        f->length = (long)r->length;
        memcpy(f->data, dev.flash + (r->data.address - FLASH_BASE), r->length);
    }
    if (l == &fixed)
        tidy();
    if (written)
        memcpy(dev.flash, kept, sizeof kept);
    dev.ops = ops;
    dev.cut = cut;
    dev.traps = traps;
    dev.strays = strays;
    dev.far = far;
    dev.cr = cr;
    dev.keys = keys;
}

static void lookup(const logic *l, const char *name, found *f)
{
    lookup_after(l, name, f, 1);
}

static int is(const found *f, value v)
{
    static uint8_t data[SECTOR];

    if (f->length != v.length)
        return 0;
    if (v.length < 0)
        return 1;
    pattern(data, v);
    return memcmp(f->data, data, (size_t)v.length) == 0;
}

static int has(const logic *l, const char *name, value v)
{
    static found f;

    lookup(l, name, &f);
    return is(&f, v);
}

/* Both logics find the same under the name; f gets it. The fixed logic finds at its first
 * boot what stock finds at its first or, after a boot that deleted a corrupt entry and so
 * passed over the next one (S1), at its second.
 */
static void both(const char *name, found *f)
{
    static found other;

    lookup(&fixed, name, f);
    lookup(&stock, name, &other);
    if (f->length != other.length)
        lookup_after(&stock, name, &other, 2);
    assert(f->length == other.length);
    assert(f->length < 0 || memcmp(f->data, other.data, (size_t)f->length) == 0);
}

enum { NAMES = 10 };
static const char *const names[NAMES] = {"N0", "N1", "N2", "N3", "N4", "N5", "N6", "N7", "N8", "N9"};

/* ---- the format, both ways ---- */

/* Saves that meet none of stock's bugs: the two logics write the same bytes. Four names of
 * 5000 bytes, three to a sector, saved over and over: new sectors, compactions of at most
 * two entries and erases.
 */
static void test_same_bytes(void)
{
    static uint8_t by_fixed[LUMI_STORE_SIZE];
    lumi_store a, b;
    unsigned int step;

    wipe();
    power(&fixed, &a);
    memcpy(by_fixed, sector_at(0), sizeof by_fixed);
    wipe();
    power(&stock, &b);
    for (step = 0; step < 60; ++step) {
        value v = {100 + step, 5000};
        static uint8_t by_stock[LUMI_STORE_SIZE];

        save(&stock, &b, names[step * 7 % 4], v);
        memcpy(by_stock, sector_at(0), sizeof by_stock);
        memcpy(sector_at(0), by_fixed, sizeof by_fixed);
        save(&fixed, &a, names[step * 7 % 4], v);
        tidy();
        memcpy(by_fixed, sector_at(0), sizeof by_fixed);
        assert(memcmp(by_fixed, by_stock, sizeof by_fixed) == 0);
        assert(a.active == b.active && a.counter == b.counter);
        assert(has(&stock, names[step * 7 % 4], v) && has(&fixed, names[step * 7 % 4], v));
    }
}

static uint32_t random_state;

static uint32_t random_next(uint32_t below)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return (random_state >> 8) % below;
}

/* Many saves, deletes, resets and reboots by one logic. After every step each name is
 * looked up with both logics, which must agree. Written by the fixed logic, a save leaves
 * the new value or, refused, the old one; every other name keeps its value; a delete or a
 * reset leaves none; and nothing is read or written outside the store.
 */
static void test_random(const logic *writer, uint32_t seed, unsigned int steps)
{
    static found f;
    value want[NAMES];
    unsigned int step, i, refused = 0;
    lumi_store s;

    for (i = 0; i < NAMES; ++i)
        want[i] = nothing;
    random_state = seed;
    wipe();
    power(writer, &s);
    for (step = 0; step < steps; ++step) {
        unsigned int k = random_next(NAMES), what = random_next(64);
        value v = nothing;

        if (what < 3) {
            power(writer, &s);
        } else if (what < 8) {
            drop(writer, &s, names[k]);
            want[k] = nothing;
        } else if (what == 8) {
            writer->delete_all(&s);
            for (i = 0; i < NAMES; ++i)
                want[i] = nothing;
        } else {
            v.seed = seed * 100000u + step;
            v.length = what < 40   ? 16 + (long)random_next(600)
                       : what < 58 ? 600 + (long)random_next(2400)
                       : what < 63 ? 3000 + (long)random_next(6000)
                                   : 15000 + (long)random_next(1300);
            save(writer, &s, names[k], v);
        }
        if (writer == &fixed)
            tidy();
        for (i = 0; i < NAMES; ++i) {
            both(names[i], &f);
            if (writer != &fixed)
                continue;
            if (i == k && v.length >= 0 && is(&f, v))
                want[k] = v;
            else if (i == k && v.length >= 0)
                ++refused;
            assert(is(&f, want[i]));
        }
    }
    assert(writer != &fixed || refused < steps / 4);
}

/* ---- power cuts ---- */

static value fresh(unsigned int i)
{
    value v = {5000 + i, 40 + (long)i};

    return v;
}

/* The act with the power cut after every number of operations. After each cut both logics
 * read the same at the next boot; every name but the target has its value from before; the
 * target (a save: the new value `next`) has the old value, the new one, or none where
 * stock's order deletes the old entry first. target -1 is a delete of everything: each name
 * has its old value or none. Then life goes on with the fixed logic: every name that was
 * there is saved anew and found with both logics, so that no older copy comes back.
 * Returns the cuts that left the target without an entry.
 */
static unsigned int cuts(void (*prepare)(void), void (*act)(const logic *, lumi_store *), int target, value next)
{
    static found before[NAMES], now;
    unsigned int total, k, i, gone = 0;
    lumi_store s;

    prepare();
    for (i = 0; i < NAMES; ++i)
        both(names[i], &before[i]);
    power(&fixed, &s);
    act(&fixed, &s);
    total = dev.ops;
    assert(total != 0);
    for (k = 0; k <= total; ++k) {
        prepare();
        power(&fixed, &s);
        dev.cut = k;
        act(&fixed, &s);
        tidy();
        for (i = 0; i < NAMES; ++i) {
            int old;

            both(names[i], &now);
            old = now.length == before[i].length &&
                  (now.length < 0 || memcmp(now.data, before[i].data, (size_t)now.length) == 0);
            if (target < 0) {
                assert(k == total ? now.length < 0 : old || now.length < 0);
            } else if ((int)i != target) {
                assert(old);
            } else {
                assert(old || is(&now, next) || now.length < 0);
                assert(k != 0 || old);
                assert(k != total || is(&now, next));
                gone += !old && now.length < 0;
            }
        }
        power(&fixed, &s);
        for (i = 0; i < NAMES; ++i)
            if (before[i].length >= 0 || (int)i == target)
                save(&fixed, &s, names[i], fresh(i));
        tidy();
        for (i = 0; i < NAMES; ++i)
            if (before[i].length >= 0 || (int)i == target) {
                both(names[i], &now);
                assert(is(&now, fresh(i)));
            }
    }
    return gone;
}

/* The same cuts with stock's logic acting: the cuts after which a name other than the
 * target is gone.
 */
static unsigned int stock_loses(void (*prepare)(void), void (*act)(const logic *, lumi_store *), int target)
{
    static found before[NAMES], now;
    unsigned int total, k, i, lost = 0;
    lumi_store s;

    prepare();
    for (i = 0; i < NAMES; ++i)
        lookup(&stock, names[i], &before[i]);
    power(&stock, &s);
    act(&stock, &s);
    total = dev.ops;
    for (k = 0; k <= total; ++k) {
        unsigned int missing = 0;

        prepare();
        power(&stock, &s);
        dev.cut = k;
        act(&stock, &s);
        for (i = 0; i < NAMES; ++i) {
            lookup(&stock, names[i], &now);
            missing += (int)i != target && before[i].length >= 0 && now.length < 0;
        }
        lost += missing != 0;
    }
    return lost;
}

static const value cut_next = {777, 300};
static unsigned int compact_sector;

/* Two entries and room. */
static void prepare_room(void)
{
    uint32_t offset;
    value a = {1, 100}, b = {2, 200};

    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    put(0, &offset, "N1", b, 1);
}

/* One entry alone in its sector (S15). */
static void prepare_only(void)
{
    uint32_t offset;
    value a = {1, 100};

    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
}

/* A full sector with dead space, seven live entries: N0 saved anew goes to the next sector,
 * the six others follow and the full sector is erased (tests/test_lumi_store.c's
 * compaction). compact_sector 3: the next sector is 0 and the erase is of SNB 4.
 */
static void prepare_compact(void)
{
    value small = {0, 100}, dead = {40, 5100}, old = {50, 20};
    uint32_t offset;

    wipe();
    offset = headed_with(compact_sector, 1);
    small.seed = 1;
    put(compact_sector, &offset, "N1", small, 1);
    put(compact_sector, &offset, "dead", dead, 0);
    small.seed = 2;
    put(compact_sector, &offset, "N2", small, 1);
    small.seed = 3;
    put(compact_sector, &offset, "N3", small, 1);
    put(compact_sector, &offset, "dead", dead, 0);
    small.seed = 4;
    put(compact_sector, &offset, "N4", small, 1);
    put(compact_sector, &offset, "N0", old, 1);
    small.seed = 5;
    put(compact_sector, &offset, "N5", small, 1);
    dead.length = 5096;
    put(compact_sector, &offset, "dead", dead, 0);
    small.seed = 6;
    put(compact_sector, &offset, "N6", small, 1);
    assert(offset == SECTOR - 60);
}

/* A sector with live entries up to 0x100 from its end: N0 saved anew at 0x200 bytes fits
 * neither it nor its compaction, and starts the next sector.
 */
static void prepare_new_sector(void)
{
    value a = {1, 16}, b = {2, 0};
    uint32_t offset;

    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    b.length = (long)(SECTOR - 0x100 - offset - 0x28);
    put(0, &offset, "N1", b, 1);
}

/* Six entries in one sector and two in the active one. */
static void prepare_reset(void)
{
    uint32_t offset;
    unsigned int i;

    wipe();
    offset = headed_with(0, 1);
    for (i = 0; i < 6; ++i) {
        value v = {i + 1, 64};

        put(0, &offset, names[i], v, 1);
    }
    offset = headed_with(1, 2);
    for (i = 6; i < 8; ++i) {
        value v = {i + 1, 64};

        put(1, &offset, names[i], v, 1);
    }
}

static void act_save_n0(const logic *l, lumi_store *s)
{
    save(l, s, "N0", cut_next);
}

static void act_save_n2(const logic *l, lumi_store *s)
{
    save(l, s, "N2", cut_next);
}

static void act_save_n0_wide(const logic *l, lumi_store *s)
{
    value v = {778, 0x200};

    save(l, s, "N0", v);
}

static void act_reset(const logic *l, lumi_store *s)
{
    l->delete_all(s);
}

/* S7 and S12's order: what a power cut leaves at every step of each kind of write. */
static void test_cuts(void)
{
    value wide = {778, 0x200};

    assert(cuts(prepare_room, act_save_n2, 2, cut_next) == 0); /* a new name: nothing to lose */
    assert(cuts(prepare_room, act_save_n0, 0, cut_next) != 0); /* stock's order: delete, then write */
    assert(cuts(prepare_only, act_save_n0, 0, cut_next) != 0);
    assert(cuts(prepare_new_sector, act_save_n0_wide, 0, wide) != 0);
    for (compact_sector = 0; compact_sector < 4; compact_sector += 3) {
        assert(cuts(prepare_compact, act_save_n0, 0, cut_next) != 0);
        /* S7: stock deletes each entry before it copies it, and a cut between loses it. */
        assert(stock_loses(prepare_compact, act_save_n0, 0) != 0);
    }
    compact_sector = 0;
    assert(stock_loses(prepare_room, act_save_n0, 0) == 0);
    (void)cuts(prepare_reset, act_reset, -1, nothing);
}

/* ---- each fix ---- */

static lumi_config_entry *setting(lumi_config_table *table, uint32_t id)
{
    int32_t index;

    assert(lumi_config_table_find(table, id, &index));
    return &table->entries[index];
}

static int same_settings(const lumi_config_table *a, const lumi_config_table *b)
{
    unsigned int i;

    for (i = 0; i < LUMI_CONFIG_ENTRIES; ++i)
        if (a->entries[i].id != b->entries[i].id || a->entries[i].value != b->entries[i].value ||
            a->entries[i].min != b->entries[i].min || a->entries[i].max != b->entries[i].max)
            return 0;
    return 1;
}

typedef struct {
    uint32_t id;
    int32_t value, lower, upper;
} setting_record;

/* A Block Config entry's data for slot 0. */
static void block_of(uint8_t *out, const setting_record *records, unsigned int count)
{
    unsigned int i;

    out[0] = 0;
    out[1] = (uint8_t)count;
    for (i = 0; i < count; ++i) {
        put32(out + 2 + 16 * i, records[i].id);
        put32(out + 6 + 16 * i, (uint32_t)records[i].value);
        put32(out + 10 + 16 * i, (uint32_t)records[i].lower);
        put32(out + 14 + 16 * i, (uint32_t)records[i].upper);
    }
}

/* A boot's load of Block Config 0 over the defaults. */
static void boot_load(const logic *l, lumi_store *s, lumi_config_table *table)
{
    power(l, s);
    lumi_config_table_reset(table);
    l->load_block(s, table, 0);
}

/* S1: a corrupt Block Config 0 before the good one. Stock deletes the first and passes over
 * the second on that boot; fixed, the second loads at once. The boot after, both load it.
 */
static void test_s1(void)
{
    const setting_record velocity = {10, 5, 0, 127};
    uint8_t data[2 + 16], *bad;
    lumi_config_table table;
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(0, 1);
    block_of(data, &velocity, 1);
    bad = put_bytes(0, &offset, "Block Config 0", data, sizeof data, 1);
    bad[0x28 + 6] ^= 1;
    put_bytes(0, &offset, "Block Config 0", data, sizeof data, 1);
    keep();
    boot_load(&stock, &s, &table);
    assert(setting(&table, 10)->value == 64 && !(bad[3] & 0x80));
    back();
    boot_load(&fixed, &s, &table);
    tidy();
    assert(setting(&table, 10)->value == 5 && !(bad[3] & 0x80));
    boot_load(&stock, &s, &table);
    assert(setting(&table, 10)->value == 5);
    boot_load(&fixed, &s, &table);
    assert(setting(&table, 10)->value == 5 && dev.ops == 0);
}

/* S2: the record count against the entry's length, and data that leaves the sector. */
static void test_s2(void)
{
    const setting_record records[] = {{10, 90, 0, 127}, {3, 12, 0, 96}};
    value a = {1, 100}, b = {2, 200};
    uint8_t data[2 + 32], one = 0, *entry;
    lumi_config_table table, plain;
    lumi_store s;
    uint32_t offset;

    lumi_config_table_reset(&plain);
    /* Count 3 in a length for 2: stock takes record 3 from the padding (id 41) and the
     * erased flash after it; fixed, the two records apply and setting 41 stays. */
    wipe();
    offset = headed_with(0, 1);
    block_of(data, records, 2);
    data[1] = 3;
    entry = put_bytes(0, &offset, "Block Config 0", data, sizeof data, 1);
    entry[0x28 + sizeof data] = 41;
    boot_load(&stock, &s, &table);
    assert(setting(&table, 41)->value == -1 && setting(&table, 10)->value == 90);
    boot_load(&fixed, &s, &table);
    tidy();
    assert(setting(&table, 10)->value == 90 && setting(&table, 3)->value == 12 && setting(&table, 3)->max == 96);
    assert(setting(&table, 41)->value == setting(&plain, 41)->value &&
           setting(&table, 41)->max == setting(&plain, 41)->max);
    /* The neighbour: the count the length holds loads the same with both. */
    entry[0x29] = 2;
    entry[8 + 1] ^= 3 ^ 2;
    boot_load(&stock, &s, &plain);
    boot_load(&fixed, &s, &table);
    assert(same_settings(&table, &plain) && setting(&table, 3)->value == 12);
    lumi_config_table_reset(&plain);

    /* A length that runs past sector 3, and so past the store: stock's checksum reads on
     * there; fixed, nothing outside is read. Both delete the entry. The entry before it in
     * the chain and one in another sector still load. */
    wipe();
    offset = headed_with(3, 1);
    put(3, &offset, "N1", b, 1);
    entry = put_bytes(3, &offset, "Block Config 0", data, sizeof data, 1);
    put32(entry + 4, SECTOR - 8);
    offset = headed_with(0, 0);
    put(0, &offset, "N0", a, 1);
    keep();
    boot_load(&stock, &s, &table);
    assert(dev.far != 0 && !(entry[3] & 0x80));
    back();
    boot_load(&fixed, &s, &table);
    tidy();
    assert(!(entry[3] & 0x80) && all_free(&s));
    assert(same_settings(&table, &plain));
    assert(has(&fixed, "N0", a) && has(&fixed, "N1", b) && has(&stock, "N0", a) && has(&stock, "N1", b));

    /* A Block Config of one byte has no count. */
    wipe();
    offset = headed_with(0, 1);
    put_bytes(0, &offset, "Block Config 0", &one, 1, 1);
    boot_load(&fixed, &s, &table);
    tidy();
    assert(same_settings(&table, &plain) && all_free(&s));
}

/* S17: lengths whose step leaves the sector. */
static void test_s17(void)
{
    value a = {1, 100}, b = {2, 300};
    uint8_t none = 0, *entry;
    lumi_store s;
    uint32_t offset;

    /* A deleted entry whose step wraps to address 0: stock's walk reaches its udf. Fixed,
     * the chain ends there: the entry before it is found, the sector has no room, and the
     * next save starts a sector, takes the live entry along and erases this one. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    entry = put_bytes(0, &offset, "wrap", &none, 0, 0);
    put32(entry + 4, 0u - (LUMI_STORE_BASE + (uint32_t)(entry - sector_at(0))) - 0x28);
    keep();
    power(&stock, &s);
    assert(stock.find(&s, "none") == NULL && dev.traps != 0);
    back();
    power(&fixed, &s);
    assert(fixed.find(&s, "none") == NULL);
    save(&fixed, &s, "N1", b);
    tidy();
    assert(has(&fixed, "N0", a) && has(&fixed, "N1", b) && has(&stock, "N0", a) && has(&stock, "N1", b));
    assert(erased(0) && s.active == 1);

    /* A step of 0, on which stock's walk never ends: fixed, the lookup deletes the entry. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    entry = put_bytes(0, &offset, "N2", &none, 0, 1);
    put32(entry + 4, 0xFFFFFFD8u);
    power(&fixed, &s);
    assert(fixed.find(&s, "N2") == NULL && !(entry[3] & 0x80) && all_free(&s));
    tidy();
    assert(has(&fixed, "N0", a));

    /* The neighbour: a header cut off after its first word has length 0xFFFFFFFF, which
     * stock steps over as 0x28 bytes. Fixed keeps that step, so the entry stock wrote after
     * it is found by both, and the next save's cleanup deletes the stub. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    entry = sector_at(0) + offset;
    memcpy(entry, "LFC\x87", 4);
    offset += 0x28;
    put(0, &offset, "N1", b, 1);
    assert(has(&fixed, "N0", a) && has(&fixed, "N1", b) && has(&stock, "N1", b));
    power(&fixed, &s);
    save(&fixed, &s, "N0", cut_next);
    tidy();
    assert(entry[3] == 0x07 && has(&fixed, "N0", cut_next) && has(&fixed, "N1", b) && has(&stock, "N1", b));
}

/* S6: the compaction of six live entries. Stock moves five and erases the sixth with the
 * sector; fixed, all six are in the new sector.
 */
static void test_s6(void)
{
    unsigned int i, missing = 0;
    lumi_store s;

    compact_sector = 0;
    prepare_compact();
    keep();
    power(&stock, &s);
    act_save_n0(&stock, &s);
    for (i = 1; i < 7; ++i)
        missing += has(&stock, names[i], nothing);
    assert(missing == 1 && has(&stock, "N5", nothing) && erased(0));
    back();
    power(&fixed, &s);
    act_save_n0(&fixed, &s);
    tidy();
    for (i = 1; i < 7; ++i) {
        value v = {i, 100};

        assert(has(&fixed, names[i], v) && has(&stock, names[i], v));
    }
    assert(has(&fixed, "N0", cut_next) && erased(0) && s.active == 1 && all_free(&s));
}

/* S7: what a power cut between a move's copy and its delete leaves, two live entries the
 * same: the fixed logic reads the one value, and its next save or delete of the name takes
 * both. Stock's logic deletes the first only, and reads the old value from the second.
 */
static void test_s7(void)
{
    value a = {1, 100}, b = {2, 200};
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    put(0, &offset, "N1", b, 1);
    offset = headed_with(1, 2);
    put(1, &offset, "N1", b, 1);
    assert(has(&fixed, "N1", b) && has(&stock, "N1", b));
    keep();
    power(&stock, &s);
    save(&stock, &s, "N1", cut_next);
    assert(has(&stock, "N1", b));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N1", cut_next);
    tidy();
    assert(has(&fixed, "N1", cut_next) && has(&stock, "N1", cut_next) && has(&fixed, "N0", a));
    back();
    power(&fixed, &s);
    drop(&fixed, &s, "N1");
    tidy();
    assert(has(&fixed, "N1", nothing) && has(&stock, "N1", nothing) && has(&fixed, "N0", a) && dev.ops == 2);
    /* The neighbour: one entry, one delete. */
    power(&fixed, &s);
    drop(&fixed, &s, "N0");
    assert(has(&fixed, "N0", nothing) && dev.ops == 1);
}

/* No entry in docs/STOCK_QUIRKS.md: a deleted entry whose length makes the room left in the
 * sector wrap. Stock then writes the next entry at 0xFFFFFFF0 and from address 0 on (its
 * end check wraps too). Fixed, the chain ends at that entry and the save starts a sector.
 */
static void test_wrapped_room(void)
{
    value a = {1, 100}, b = {2, 200};
    uint8_t none = 0, *entry;
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(0, 1);
    entry = put_bytes(0, &offset, "wrap", &none, 0, 0);
    put32(entry + 4, 0xFFFFFFF0u - (LUMI_STORE_BASE + 8) - 0x28);
    keep();
    power(&stock, &s);
    save(&stock, &s, "N1", b);
    assert(dev.strays != 0 && has(&stock, "N1", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", a);
    save(&fixed, &s, "N1", b);
    tidy();
    assert(has(&fixed, "N0", a) && has(&fixed, "N1", b) && has(&stock, "N1", b));
}

/* S8: the factory reset. Stock deletes every other entry; fixed, all. */
static void test_s8(void)
{
    unsigned int i, left_over = 0;
    lumi_store s;

    prepare_reset();
    keep();
    power(&stock, &s);
    stock.delete_all(&s);
    for (i = 0; i < 8; ++i)
        left_over += !has(&stock, names[i], nothing);
    assert(left_over == 4);
    back();
    power(&fixed, &s);
    fixed.delete_all(&s);
    tidy();
    for (i = 0; i < 8; ++i)
        assert(has(&fixed, names[i], nothing) && has(&stock, names[i], nothing));
    /* The neighbour: one entry, which both delete. */
    prepare_only();
    power(&stock, &s);
    stock.delete_all(&s);
    assert(has(&stock, "N0", nothing));
    prepare_only();
    power(&fixed, &s);
    fixed.delete_all(&s);
    assert(has(&fixed, "N0", nothing) && dev.ops == 1);
}

/* S9: a corrupt entry met by the save's cleanup. Stock writes addresses 0 and 4 and reads 8
 * and 0xC; fixed, nothing leaves the store and the result on flash is the same.
 */
static void test_s9(void)
{
    static uint8_t by_stock[LUMI_STORE_SIZE];
    value a = {1, 100}, b = {2, 100}, c = {3, 100};
    lumi_store s;
    uint32_t offset;
    uint8_t *bad;

    wipe();
    offset = headed_with(0, 1);
    bad = put(0, &offset, "N3", c, 1);
    bad[0x28] ^= 1;
    put(0, &offset, "N0", a, 1);
    put(0, &offset, "N1", b, 1);
    keep();
    power(&stock, &s);
    save(&stock, &s, "N0", cut_next);
    assert(dev.strays == 2 && dev.far == 2 && !all_free(&s));
    memcpy(by_stock, sector_at(0), sizeof by_stock);
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", cut_next);
    tidy();
    assert(!(bad[3] & 0x80) && all_free(&s));
    assert(memcmp(by_stock, sector_at(0), sizeof by_stock) == 0);
    assert(has(&fixed, "N0", cut_next) && has(&fixed, "N1", b));
}

/* S11: every sector nearly full. Stock's room check wraps, it deletes the old entry and
 * then finds no room; fixed, the save is refused before anything is written.
 */
static void test_s11(void)
{
    static const char *const fill_name[4] = {"f0", "f1", "f2", "f3"};
    value a = {1, 16}, wide = {2, 0x200};
    unsigned int sector;
    lumi_store s;
    uint32_t offset;

    wipe();
    for (sector = 0; sector < 4; ++sector) {
        offset = headed_with(sector, sector + 1);
        if (sector == 0)
            put(0, &offset, "N0", a, 1);
        put_up_to(sector, &offset, fill_name[sector], 0x100, 1);
    }
    keep();
    power(&stock, &s);
    assert(s.active == 3);
    save(&stock, &s, "N0", wide);
    assert(has(&stock, "N0", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", wide);
    tidy();
    assert(dev.ops == 0 && has(&fixed, "N0", a));
}

/* S12: a save over an entry when the new one will find no sector. Stock has deleted the old
 * entry by then; fixed, the save is refused with the old entry in place. And no entry in
 * docs/STOCK_QUIRKS.md: the new entry going into the old one's own, just erased sector,
 * which stock then compacts into itself and erases.
 */
static void test_s12(void)
{
    value a = {1, 16}, b = {2, 100}, wide = {3, 0x200};
    unsigned int sector;
    lumi_store s;
    uint32_t offset;

    /* It would fit the old entry's sector once compacted, but no sector is blank. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    put(0, &offset, "N1", b, 1);
    put_up_to(0, &offset, "dead", 0x100, 0);
    for (sector = 1; sector < 3; ++sector) {
        offset = headed_with(sector, sector + 1);
        put(sector, &offset, names[sector + 1], b, 1);
        put_up_to(sector, &offset, "dead", 0x100, 0);
    }
    offset = headed_with(3, 4);
    put_up_to(3, &offset, "N4", 0x100, 1);
    keep();
    power(&stock, &s);
    save(&stock, &s, "N0", wide);
    assert(has(&stock, "N0", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", wide);
    tidy();
    assert(dev.ops == 0 && has(&fixed, "N0", a) && has(&fixed, "N1", b));

    /* It fits no sector even compacted, and fewer than three are blank. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    put_up_to(0, &offset, "N1", 0x180, 1);
    offset = headed_with(1, 2);
    put_up_to(1, &offset, "N2", 0x180, 1);
    keep();
    power(&stock, &s);
    assert(s.active == 1);
    save(&stock, &s, "N0", wide);
    assert(has(&stock, "N0", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", wide);
    tidy();
    assert(dev.ops == 0 && has(&fixed, "N0", a));

    /* The neighbour, and the sector kept: the old entry is its sector's last live one, so
     * the cleanup erases that sector and the new entry goes there. Stock then moves the new
     * entry within the sector and erases it: the setting is gone. Fixed, it is saved. */
    wipe();
    offset = headed_with(0, 1);
    put(0, &offset, "N0", a, 1);
    put_up_to(0, &offset, "dead", 0x100, 0);
    offset = headed_with(1, 2);
    put_up_to(1, &offset, "N1", 0x100, 1);
    for (sector = 2; sector < 4; ++sector) {
        offset = headed_with(sector, 0);
        put(sector, &offset, names[sector], b, 1);
    }
    keep();
    power(&stock, &s);
    assert(s.active == 1);
    save(&stock, &s, "N0", wide);
    assert(has(&stock, "N0", nothing) && erased(0));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", wide);
    tidy();
    assert(has(&fixed, "N0", wide) && has(&stock, "N0", wide) && s.active == 0);
    assert(has(&fixed, "N2", b) && has(&fixed, "N3", b));
}

/* S13: an entry that ends on the store's last byte. Stock writes its header and no data;
 * fixed, the data too, and stock's logic reads it.
 */
static void test_s13(void)
{
    static uint8_t data[64];
    value v = {3, 64};
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(3, 1);
    put_up_to(3, &offset, "N1", 0x28 + 64, 1);
    keep();
    power(&stock, &s);
    save(&stock, &s, "N0", v);
    assert(sector_at(3)[SECTOR - 64 - 0x28] == 'L' && sector_at(3)[SECTOR - 1] == 0xFF);
    assert(has(&stock, "N0", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", v);
    tidy();
    pattern(data, v);
    assert(memcmp(sector_at(3) + SECTOR - 64, data, 64) == 0);
    assert(has(&fixed, "N0", v) && has(&stock, "N0", v));
}

/* S16: records given back. Stock's Block Config load keeps its record, and so does an open
 * whose checksum fails: after 32 nothing opens until the next boot.
 */
static void test_s16(void)
{
    const setting_record velocity = {10, 5, 0, 127};
    value a = {1, 100};
    uint8_t data[2 + 16];
    lumi_config_table table;
    unsigned int i;
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(0, 1);
    block_of(data, &velocity, 1);
    put_bytes(0, &offset, "Block Config 0", data, sizeof data, 1);
    put(0, &offset, "N0", a, 1);
    boot_load(&stock, &s, &table);
    for (i = 0; i < 40; ++i)
        stock.load_block(&s, &table, 0);
    assert(stock.find(&s, "N0") == NULL);
    boot_load(&fixed, &s, &table);
    for (i = 0; i < 40; ++i)
        fixed.load_block(&s, &table, 0);
    assert(all_free(&s) && setting(&table, 10)->value == 5 && fixed.find(&s, "N0") != NULL);

    wipe();
    offset = headed_with(0, 1);
    for (i = 0; i < 40; ++i) {
        value v = {10 + i, 4};

        put(0, &offset, "N9", v, 1)[0x28] ^= 1;
    }
    put(0, &offset, "N0", a, 1);
    keep();
    power(&stock, &s);
    for (i = 0; i < 8; ++i)
        assert(stock.find(&s, "N9") == NULL);
    assert(stock.find(&s, "N0") == NULL);
    back();
    power(&fixed, &s);
    assert(fixed.find(&s, "N9") == NULL && all_free(&s));
    tidy();
    assert(dev.ops == 40 && fixed.find(&s, "N0") != NULL);
}

/* No entry in docs/STOCK_QUIRKS.md: a sector whose marker is 0xFFFFFFFF (a power cut
 * between the two words of the sector header leaves one) and that holds entries. Stock's
 * cleanup erases it at every save over an entry, with the other entries; fixed, a sector
 * with a live entry is kept.
 */
static void test_keep(void)
{
    value a = {1, 100}, b = {2, 200};
    lumi_store s;
    uint32_t offset;

    wipe();
    offset = headed_with(0, 0xFFFFFFFFu);
    put(0, &offset, "N0", a, 1);
    put(0, &offset, "N1", b, 1);
    keep();
    power(&stock, &s);
    save(&stock, &s, "N0", cut_next);
    assert(has(&stock, "N0", cut_next) && has(&stock, "N1", nothing));
    back();
    power(&fixed, &s);
    save(&fixed, &s, "N0", cut_next);
    tidy();
    assert(has(&fixed, "N0", cut_next) && has(&fixed, "N1", b) && has(&stock, "N1", b));
}

/* The settings' way into the key engine: a value outside its byte is clamped to the byte,
 * where the replica returns LUMI_KEYS_INVALID (which stops the application).
 */
static void test_config(void)
{
    lumi_keys_config config, other;
    lumi_chord_config chord;
    lumi_config_table table;

    lumi_config_table_reset(&table);
    lumi_keys_config_defaults(&config);
    lumi_keys_config_defaults(&other);
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && stock.keys_config(&table, &other) == LUMI_KEYS_OK);
    assert(memcmp(&config, &other, sizeof config) == 0);
    setting(&table, 10)->value = 300;
    assert(stock.keys_config(&table, &other) == LUMI_KEYS_INVALID);
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && config.velocity_sensitivity == 255);
    assert(lumi_store_keys_config_live(&table, &config) == LUMI_KEYS_OK && config.velocity_sensitivity == 255);
    setting(&table, 10)->value = -7;
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && config.velocity_sensitivity == 0);
    setting(&table, 10)->value = 64;
    setting(&table, 4)->value = 500;
    assert(stock.keys_config(&table, &other) == LUMI_KEYS_INVALID);
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && config.octave == 127);
    setting(&table, 4)->value = -500;
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && config.octave == -128);
    setting(&table, 24)->value = 0x7FFFFFFF;
    setting(&table, 22)->value = -0x7FFFFFFF;
    assert(lumi_store_chord_config(&table, &chord) == LUMI_KEYS_OK && chord.chord == 0x7FFFFFFF);
#if LUMI_FIX_V14
    /* V14: config 76, the program's velocity curve, into the key engine; 0 by default. A value
     * outside the byte is the byte's end with the clamp, and no curve without it: neither
     * stops the application. */
    lumi_config_table_reset(&table);
    assert(lumi_store_keys_config_live(&table, &config) == LUMI_KEYS_OK && config.velocity_mark == 0);
    setting(&table, 76)->value = 98;
    assert(lumi_store_keys_config_live(&table, &config) == LUMI_KEYS_OK && config.velocity_mark == 98);
    assert(stock.keys_config(&table, &other) == LUMI_KEYS_OK && other.velocity_mark == 98);
    setting(&table, 76)->value = 300;
    assert(fixed.keys_config(&table, &config) == LUMI_KEYS_OK && config.velocity_mark == 255);
    assert(stock.keys_config(&table, &other) == LUMI_KEYS_OK && other.velocity_mark == 0);
    assert(lumi_keys_velocity_curve(60, config.velocity_mark) == 60);
#endif
}

int main(void)
{
    test_s1();
    test_s2();
    test_s17();
    test_s6();
    test_s7();
    test_wrapped_room();
    test_s8();
    test_s9();
    test_s11();
    test_s12();
    test_s13();
    test_s16();
    test_keep();
    test_config();
    test_same_bytes();
    test_random(&fixed, 1, 1500);
    test_random(&fixed, 2, 1500);
    test_random(&stock, 3, 1500);
    test_cuts();
    puts("fix_store: S1 S2 S6-S9 S11-S13 S16 S17, kept sectors, the settings clamp, both formats and the power cuts pass");
    return 0;
}
