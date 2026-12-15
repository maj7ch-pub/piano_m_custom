/* Config first use and lookup on the constructor's shared address space.
 * No module init, state copy-back, or vendor-code fallback is performed. */
#ifndef LUMI_CONFIG_SHARED_H
#define LUMI_CONFIG_SHARED_H

#include "lumi_address_bus.h"
#include "lumi_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CONFIG_TABLE_BYTES (20u * LUMI_CONFIG_ENTRIES)
#define LUMI_CONFIG_OBJECT 0x2000C304u

typedef struct {
    const lumi_address_bus *bus;
    /* Binding to the caller's source-built serialized defaults, NOT a default
     * pointer into the proprietary image. Read as bytes, then copied twice. */
    uint32_t defaults;
} lumi_config_shared_env;

/* Serialize the existing original-C defaults into stock's 20-byte records,
 * including padding and flags. No proprietary image is needed. NULL: no op. */
void lumi_config_defaults_image(uint8_t image[LUMI_CONFIG_TABLE_BYTES]);

/* Byte offset of that image; 0 past its end. */
uint8_t lumi_config_defaults_byte(uint32_t offset);

/* Stock 0x08023510. Missing callbacks/env: 0 with no effects. Low guard bit
 * skips first use; all untouched bytes and redundant accesses are retained. */
uint32_t lumi_config_shared_singleton(const lumi_config_shared_env *env);

/* Stock 0x080235CA/0x08023590 on object. A memo hit trusts its full index as
 * stock does, even when it is outside the table. Missing bus: 0, no effects. */
uint32_t lumi_config_shared_value(const lumi_address_bus *bus, uint32_t object, uint32_t id);

/* Stock lookup 0x08023590. index is a caller-local result, not a bus write;
 * it is unchanged on a miss. A matching memo index is deliberately unchecked. */
int lumi_config_shared_find(const lumi_address_bus *bus, uint32_t object, uint32_t id,
                            uint32_t *index);
uint32_t lumi_config_shared_max(const lumi_address_bus *bus, uint32_t object, uint32_t id);

/* Stock 0x08026178 / 0x080261B2. Range orders signed bounds and clamps with
 * the lower comparison first, keeping exact sparse writes and dirty holes. */
void lumi_config_shared_clear_flags(const lumi_address_bus *bus, uint32_t object);
void lumi_config_shared_range(const lumi_address_bus *bus, uint32_t object, uint32_t id,
                              int32_t lower, int32_t upper);

/* Stock 0x08028E10 / 0x0802A410. Both perform their own singleton lookup.
 * Announcement sends through the live Nordic queue before channel stores. */
void lumi_config_shared_repair(const lumi_config_shared_env *env);
void lumi_config_shared_announce(const lumi_config_shared_env *env);

#ifdef __cplusplus
}
#endif

#endif
