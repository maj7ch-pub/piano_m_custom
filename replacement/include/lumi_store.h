/* Stock's settings store: flash sectors 1 to 4 (16 KiB each, from 0x08004000)
 * holding named entries with an XOR-8 checksum, and 32 records in RAM that open
 * entries and carry saves.
 *
 * lumi_store reproduces stock's store as it is (docs/STOCK_QUIRKS.md, S series):
 * every store read, flash program, sector erase and FLASH register access goes
 * through a bus at stock's 32-bit addresses and in stock's order. That includes
 * reads past an entry or past the store, and the words stock writes at address
 * 0 when a record open fails during a save.
 *
 * That is the store with the fixes off (lumi_fix.h). With them on
 * (docs/fixes/store.md) the format on flash is the same and the comments below
 * hold except that: no read or write leaves the store's four sectors; a failed
 * open and lumi_store_load_block give their record back; lumi_store_find_name
 * starts again after an open that deleted an entry; lumi_store_delete_key also
 * deletes the entry's identical live copies; lumi_store_load_block takes no
 * more records than the entry's length holds; lumi_store_delete_all deletes
 * every entry; and the config functions clamp a value that does not fit its
 * field, so they return LUMI_KEYS_INVALID only for a NULL argument or a table
 * without the id.
 */
#ifndef LUMI_STORE_H
#define LUMI_STORE_H

#include "lumi_chord.h"
#include "lumi_config.h"
#include "lumi_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_STORE_BASE 0x08004000u
#define LUMI_STORE_SECTORS 4
#define LUMI_STORE_SECTOR_SIZE 0x4000u
#define LUMI_STORE_SIZE (LUMI_STORE_SECTORS * LUMI_STORE_SECTOR_SIZE)
#define LUMI_STORE_NAME_SIZE 16 /* in an entry header; a record adds a NUL */
#define LUMI_STORE_RECORDS 32
#define LUMI_STORE_BLOCK_SIZE 0x6B2u /* the Block Config save buffer */

/* Every access the store makes. read: size 1 or 4; a size-4 read can be
 * unaligned, as stock's. write: a 32-bit word (flash programs, the FLASH
 * registers, address 0). trap: stock's udf in the entry walk; on the device it
 * does not return.
 */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address, unsigned int size);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*trap)(void *context);
} lumi_store_bus;

/* What stock's data pointer points at: a stock address read through the bus,
 * or a RAM buffer holding the data of a save. None: address 0 and no buffer.
 */
typedef struct {
    uint32_t address;
    const uint8_t *buffer;
} lumi_store_data;

/* Stock's 0x30-byte record, offsets as stock's. Free when its data is none. */
typedef struct {
    lumi_store_data data;                /* +0 */
    uint32_t length;                     /* +4 */
    uint8_t key[8];                      /* +8: the checksum of the data */
    uint8_t stored[8];                   /* +0x10: the checksum in the entry header */
    char tag[3];                         /* +0x18 */
    char name[LUMI_STORE_NAME_SIZE + 1]; /* +0x1B */
    uint8_t replace;                     /* +0x2C: the writer looks the name up */
    uint8_t bit6;                        /* +0x2D: written as header flags bit 6 */
} lumi_store_record;

/* Stock's store object 0x20012194. */
typedef struct {
    const lumi_store_bus *bus;
    lumi_store_record record[LUMI_STORE_RECORDS];
    uint32_t active;  /* +0x604: the sector saves go to */
    uint32_t counter; /* +0x608: the last sector marker written */
} lumi_store;

/* Stock 0x08029DA4: every record as from lumi_store_record_init, counter 0, and
 * active the last sector whose marker word is neither 0 nor 0xFFFFFFFF (0 if none).
 */
void lumi_store_init(lumi_store *store, const lumi_store_bus *bus);

/* Stock's boot (0x0802EA8C): erases each sector that is not blank and not headed BFS1. */
void lumi_store_boot_erase(lumi_store *store);

/* Low-level constructor callees, also used by the store above. Required bus
 * callbacks; missing callbacks return 0 without effects. Blank tests the first
 * 32 words only; sector 4 reads address 0, as stock 0x08028510 does. Erase
 * (0x08022830) returns 0 for sectors above 3, else 1 after the FLASH sequence.
 * A bus is not authorization to access a physical device.
 */
int lumi_store_sector_blank(const lumi_store_bus *bus, uint32_t sector);
int lumi_store_sector_erase(const lumi_store_bus *bus, uint32_t sector);

/* Stock 0x08028610: data none, length 0, keys FF 00 .., tag "NUL", name empty,
 * replace 1, bit6 0.
 */
void lumi_store_record_init(lumi_store_record *record);

/* Stock 0x080285E8: up to 17 characters, NUL-padded. */
void lumi_store_set_name(char name[LUMI_STORE_NAME_SIZE + 1], const char *source);

/* Stock 0x08025D44: with data not none and length below 0x100000, sets the
 * record's data, length and key; otherwise leaves the record as it is.
 */
void lumi_store_checksum(lumi_store *store, lumi_store_record *record, lumi_store_data data,
                         uint32_t length);

/* Stock 0x08029E7E: claims the first free record for the first live entry with
 * this header key. NULL when none is free or none has the key; NULL also when
 * the checksum fails, after deleting the entry, with the record still claimed.
 */
lumi_store_record *lumi_store_open(lumi_store *store, const uint8_t key[8]);

/* Frees the record, as stock writes 0 to its data and length. */
void lumi_store_close(lumi_store_record *record);

/* Stock 0x08027D24: opens the first entry, by live index counted once at the
 * start, whose name equals name (17 characters or more never do) and that opens.
 */
lumi_store_record *lumi_store_find_name(lumi_store *store, const char *name);

/* Stock 0x08029B38: deletes the first live entry with this header key. */
void lumi_store_delete_key(lumi_store *store, const uint8_t key[8]);

/* Stock's writer 0x0802CCC4 with a copy of the record. */
void lumi_store_write(lumi_store *store, const lumi_store_record *record);

/* Stock 0x0802C768 up to its call of 0x0802C71C: applies "Block Config <slot>"
 * (slot < 10) to the table. The entry: slot byte, record count, then 16-byte
 * records {u32 id (low byte used), i32 value, i32 lower, i32 upper}. Each
 * record sets the range, then the value clamped into it, upper bound last; ids
 * the table does not hold are skipped. The count is not checked against the
 * entry's length. The record it opens stays claimed, as stock's.
 */
void lumi_store_load_block(lumi_store *store, lumi_config_table *table, unsigned int slot);

/* Stock 0x0802D128: saves the table as "Block Config <slot>" (slot < 10). */
void lumi_store_save_block(lumi_store *store, const lumi_config_table *table, unsigned int slot);

/* Stock 0x0802D05C from its name lookup on, with 0x0802D008: saves the program
 * as "littlefoot_v1". The caller has done stock's checks first: the dirty flag,
 * a valid program and a length above 32.
 */
void lumi_store_save_program(lumi_store *store, lumi_store_data program, uint32_t length);

/* Stock's factory reset (0x0802E0D8) up to its config reset: deletes by live
 * index, counted once at the start.
 */
void lumi_store_delete_all(lumi_store *store);

/* The engine config the table gives, with m = min(3, config 20 & 0xFF)
 * choosing glide and pressure. board_variant and key_handler are not config
 * entries and are left as they are. arpeggiator is 0: stock has no native
 * arpeggiator, and config 25 (arpPattern) is read only by LittleFoot programs.
 * The table's memo is left as it is. LUMI_KEYS_INVALID if a value does not fit
 * its field; lumi_keys_init still checks the ranges.
 */
int lumi_store_keys_config(const lumi_config_table *table, lumi_keys_config *config);

/* Key-processing settings only: chord metadata is left to the actual note
 * router and is set to 0 in the key config. Thus a wide chord id does not
 * refuse a frame that never looks up that chord. Handler/board are retained. */
int lumi_store_keys_config_live(const lumi_config_table *table, lumi_keys_config *config);

/* The chord router config the table gives (ids 24, 22, 27, 5, 6).
 * LUMI_KEYS_INVALID if a value does not fit its field; lumi_chord_note still
 * checks the ranges.
 */
int lumi_store_chord_config(const lumi_config_table *table, lumi_chord_config *config);

#ifdef __cplusplus
}
#endif

#endif
