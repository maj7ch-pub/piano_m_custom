/* Store operations on the application's live address bus. No aggregate module
 * initialization, state projection/copy-back, or proprietary callee fallback.
 * A bus is not authorization to access a physical device. */
#ifndef LUMI_STORE_SHARED_H
#define LUMI_STORE_SHARED_H

#include "lumi_address_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const lumi_address_bus *bus;
    void *context;
    /* These callbacks execute native first-use implementations on this bus.
     * The store callback may wrap the constructor's validated store role. */
    uint32_t (*store_singleton)(void *context);
    uint32_t (*config_singleton)(void *context);
    /* The actual native nested UI refresh, not a scripted success. Called by
     * load_block after every path, including an absent record or slot >= 10. */
    void (*ui)(void *context);
    /* Nonreturning on device: the walk's UDF or an unbound virtual method. */
    void (*trap)(void *context);
    /* Caller-bound source-built data. Access widths/order match the stock
     * NUL tag, empty name, Block Config template and BFS1 signature reads. */
    uint32_t null_tag;
    uint32_t empty_name;
    uint32_t block_name;
    uint32_t bfs_name;
    /* Native flash-program implementation's bound virtual-method identity.
     * delete reads the live vtable and method before dispatching it. */
    uint32_t program_method;
} lumi_store_shared_env;

uint32_t lumi_store_shared_singleton(const lumi_store_shared_env *env);
uint32_t lumi_store_shared_find_name(const lumi_store_shared_env *env, uint32_t store,
                                    uint32_t name);
/* Keys are call-time by-value words, exactly as the stock ABI passes them. */
uint32_t lumi_store_shared_open(const lumi_store_shared_env *env, uint32_t store,
                               uint32_t key_low, uint32_t key_high);
void lumi_store_shared_close(const lumi_address_bus *bus, uint32_t record);
void lumi_store_shared_delete_key(const lumi_store_shared_env *env, uint32_t store,
                                  uint32_t key_low, uint32_t key_high);
/* Snapshots the 0x30-byte caller record in word order, then runs the by-value
 * writer. The data pointer remains live memory; pool padding is never cleared. */
void lumi_store_shared_write(const lumi_store_shared_env *env, uint32_t store, uint32_t record);
void lumi_store_shared_save_block(const lumi_store_shared_env *env, uint32_t config,
                                  uint32_t store, uint32_t slot);
/* Stock 0x0802C768 as a whole: config singleton, store singleton, overlay on
 * LIVE config through lumi_config_shared_find, then the native UI callback.
 * The opened record remains claimed. Main performs repair/announcement later. */
void lumi_store_shared_load_block(const lumi_store_shared_env *env, uint32_t slot);

#ifdef __cplusplus
}
#endif
#endif
