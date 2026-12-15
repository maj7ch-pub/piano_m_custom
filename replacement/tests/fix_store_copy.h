/* A second copy of the store (src/lumi_store.c) inside a fix test, beside the one the test
 * links: its functions are stock_..., and it takes the switches the including file has
 * defined before this line. With every store switch 0 it is the stock replica's logic.
 * The copy's static functions and macros (put32, sector_base, FLASH_CR, ...) are then the
 * test's too. Include it first, before the test's own definitions.
 */
#ifndef FIX_STORE_COPY_H
#define FIX_STORE_COPY_H

#include "lumi_store.h"

#define lumi_store_init stock_init
#define lumi_store_boot_erase stock_boot_erase
#define lumi_store_sector_blank stock_sector_blank
#define lumi_store_sector_erase stock_sector_erase
#define lumi_store_record_init stock_record_init
#define lumi_store_set_name stock_set_name
#define lumi_store_checksum stock_checksum
#define lumi_store_open stock_open
#define lumi_store_close stock_close
#define lumi_store_find_name stock_find_name
#define lumi_store_delete_key stock_delete_key
#define lumi_store_write stock_write
#define lumi_store_load_block stock_load_block
#define lumi_store_save_block stock_save_block
#define lumi_store_save_program stock_save_program
#define lumi_store_delete_all stock_delete_all
#define lumi_store_keys_config stock_keys_config
#define lumi_store_keys_config_live stock_keys_config_live
#define lumi_store_chord_config stock_chord_config

void lumi_store_init(lumi_store *store, const lumi_store_bus *bus);
void lumi_store_boot_erase(lumi_store *store);
int lumi_store_sector_blank(const lumi_store_bus *bus, uint32_t sector);
int lumi_store_sector_erase(const lumi_store_bus *bus, uint32_t sector);
void lumi_store_record_init(lumi_store_record *record);
void lumi_store_set_name(char name[LUMI_STORE_NAME_SIZE + 1], const char *source);
void lumi_store_checksum(lumi_store *store, lumi_store_record *record, lumi_store_data data, uint32_t length);
lumi_store_record *lumi_store_open(lumi_store *store, const uint8_t key[8]);
void lumi_store_close(lumi_store_record *record);
lumi_store_record *lumi_store_find_name(lumi_store *store, const char *name);
void lumi_store_delete_key(lumi_store *store, const uint8_t key[8]);
void lumi_store_write(lumi_store *store, const lumi_store_record *record);
void lumi_store_load_block(lumi_store *store, lumi_config_table *table, unsigned int slot);
void lumi_store_save_block(lumi_store *store, const lumi_config_table *table, unsigned int slot);
void lumi_store_save_program(lumi_store *store, lumi_store_data program, uint32_t length);
void lumi_store_delete_all(lumi_store *store);
int lumi_store_keys_config(const lumi_config_table *table, lumi_keys_config *config);
int lumi_store_keys_config_live(const lumi_config_table *table, lumi_keys_config *config);
int lumi_store_chord_config(const lumi_config_table *table, lumi_chord_config *config);

#include "../src/lumi_store.c"

#undef lumi_store_init
#undef lumi_store_boot_erase
#undef lumi_store_sector_blank
#undef lumi_store_sector_erase
#undef lumi_store_record_init
#undef lumi_store_set_name
#undef lumi_store_checksum
#undef lumi_store_open
#undef lumi_store_close
#undef lumi_store_find_name
#undef lumi_store_delete_key
#undef lumi_store_write
#undef lumi_store_load_block
#undef lumi_store_save_block
#undef lumi_store_save_program
#undef lumi_store_delete_all
#undef lumi_store_keys_config
#undef lumi_store_keys_config_live
#undef lumi_store_chord_config

#endif
