/* The store's write guard alone (LUMI_FIX_STORE_GUARD, docs/fixes/store.md): a copy of the
 * store with every other store switch off, so that stock's bugs still aim their writes
 * outside the store's four sectors, and the guard has to stop them. tests/test_fix_store.c
 * shows the same inputs with the guard off (the writes arrive) and with every fix on (they
 * are not attempted).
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
#define LUMI_FIX_STORE_GUARD 1
#define LUMI_FIX_STORE_KEEP 0
#define LUMI_FIX_STORE_CONFIG 0
#include "fix_store_copy.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The store's sectors and the FLASH registers. Counted: the word programs that landed in
 * the store, the erases, and every other write that is not a register's (strays).
 */
static struct {
    uint8_t flash[LUMI_STORE_SIZE];
    uint32_t cr, keys;
    unsigned int programs, erases, strays;
} dev;

static uint32_t m_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value = 0, at = address - LUMI_STORE_BASE;
    unsigned int i;

    (void)context;
    if (address == FLASH_SR)
        return 0;
    if (address == FLASH_CR)
        return dev.cr;
    for (i = 0; i < size; ++i)
        value |= (uint32_t)(at + i < LUMI_STORE_SIZE ? dev.flash[at + i] : 0xFF) << 8 * i;
    return value;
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
        if ((value & CR_SER) && (value & CR_STRT)) {
            uint32_t snb = (value >> 3) & 0xFu;

            if (snb < 1 || snb > 4) {
                ++dev.strays;
            } else {
                ++dev.erases;
                memset(dev.flash + (snb - 1) * LUMI_STORE_SECTOR_SIZE, 0xFF, LUMI_STORE_SECTOR_SIZE);
            }
        }
        dev.cr = value & ~CR_STRT;
    } else if (address - LUMI_STORE_BASE < LUMI_STORE_SIZE && !(address & 3u) && (dev.cr & CR_PG) &&
               !(dev.cr & CR_LOCK)) {
        ++dev.programs;
        for (i = 0; i < 4; ++i)
            dev.flash[address - LUMI_STORE_BASE + i] &= (uint8_t)(value >> 8 * i);
    } else {
        ++dev.strays;
    }
}

static void m_trap(void *context)
{
    (void)context;
}

static const lumi_store_bus tbus = {NULL, m_read, m_write, m_trap};

/* Sector 0 headed and active, the rest erased; returns the first entry's place. */
static uint8_t *fresh(void)
{
    memset(&dev, 0, sizeof dev);
    memset(dev.flash, 0xFF, sizeof dev.flash);
    dev.cr = CR_LOCK;
    memcpy(dev.flash, "BFS1", 4);
    put32(dev.flash + 4, 1);
    return dev.flash + 8;
}

/* A stock-format entry; returns the place after it. */
static uint8_t *entry_of(uint8_t *entry, const char *name, uint8_t fill, uint32_t length, int live)
{
    uint32_t i;

    memset(entry, 0, 0x28);
    memcpy(entry, "LFC", 3);
    entry[3] = live ? 0x87 : 0x07;
    put32(entry + 4, length);
    memcpy(entry + 0x10, name, strlen(name));
    put32(entry + 0x24, 0xFFFFFFFFu);
    for (i = 0; i < length; ++i) {
        entry[0x28 + i] = (uint8_t)(fill + i);
        entry[8 + (i & 7)] ^= (uint8_t)(fill + i);
    }
    return entry + 0x28 + ((length + 3u) & ~3u);
}

static void save(lumi_store *s, const char *name, uint8_t *data, uint32_t length)
{
    lumi_store_data source = {0, NULL};
    lumi_store_record r;

    source.buffer = data;
    stock_record_init(&r);
    memcpy(r.tag, "LFC", 3);
    stock_set_name(r.name, name);
    stock_checksum(s, &r, source, length);
    stock_write(s, &r);
}

int main(void)
{
    uint8_t data[48], *at;
    lumi_store_record *r;
    lumi_store s;
    unsigned int i;

    for (i = 0; i < sizeof data; ++i)
        data[i] = (uint8_t)(3 * i + 1);

    /* S9: a corrupt entry met by the save's cleanup; stock writes addresses 0 and 4. */
    at = entry_of(fresh(), "bad", 9, 40, 1);
    at[-1] ^= 1;
    at = entry_of(at, "N0", 20, 40, 1);
    entry_of(at, "N1", 30, 40, 1);
    stock_init(&s, &tbus);
    save(&s, "N0", data, sizeof data);
    assert(dev.strays == 0 && dev.programs != 0);
    r = stock_find_name(&s, "N0");
    assert(r != NULL && r->length == sizeof data);
    assert(stock_find_name(&s, "N1") != NULL);

    /* A deleted entry whose length makes the sector's room wrap: stock writes the new
     * entry's header at 0xFFFFFFF0 and its data from address 0 on. Nothing lands. */
    entry_of(fresh(), "wrap", 0, 0, 0);
    put32(dev.flash + 8 + 4, 0xFFFFFFF0u - (LUMI_STORE_BASE + 8) - 0x28);
    stock_init(&s, &tbus);
    save(&s, "N0", data, sizeof data);
    assert(dev.strays == 0 && dev.programs == 0 && dev.erases == 0);

    /* The neighbour: a save into the store lands whole, and an erase stays in it. */
    entry_of(fresh(), "N1", 30, 40, 1);
    stock_init(&s, &tbus);
    save(&s, "N0", data, sizeof data);
    assert(dev.strays == 0 && dev.programs == (0x28 + sizeof data) / 4);
    r = stock_find_name(&s, "N0");
    assert(r != NULL && memcmp(dev.flash + (r->data.address - LUMI_STORE_BASE), data, sizeof data) == 0);
    assert(stock_sector_erase(&tbus, 3) == 1 && dev.erases == 1);
    assert(stock_sector_erase(&tbus, 4) == 0 && dev.erases == 1 && dev.strays == 0);

    puts("fix_store_guard: pass");
    return 0;
}
