/* VM operations on the constructor's call-time shared address space. */
#ifndef LUMI_VM_SHARED_H
#define LUMI_VM_SHARED_H

#include "lumi_address_bus.h"
#include "lumi_keys.h"
#include "lumi_config_shared.h"
#include "lumi_store_shared.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stock 0x08028964: reset object, commit the global display, send power-saving
 * SysEx through the current Nordic ring pointer, reset ACK and add to seed.
 * object is stock's r0. No aggregate module init or state copy-back occurs.
 * These APIs return LUMI_KEYS_INVALID with no effects for missing callbacks. */
int lumi_vm_reset_shared(const lumi_address_bus *bus, uint32_t object);

/* Stock 0x08026F20 and 0x08026F7C. Commit uses the global display even when
 * reset's object argument is relocated. Power uses the entire on ^ 1 value
 * narrowed to a byte, without normalizing on to a Boolean. */
int lumi_vm_commit_shared(const lumi_address_bus *bus);
int lumi_vm_power_shared(const lumi_address_bus *bus, uint32_t on);

/* Stock 0x08025E18 / 0x08025E2E. view addresses two live bus words: header
 * pointer and capacity. Header sizes <10 return 10 without reading capacity;
 * otherwise capacity can clamp size down to zero. A missing read callback
 * gives 0 with no effects. A write callback is not needed for these queries. */
uint32_t lumi_vm_program_size_shared(const lumi_address_bus *bus, uint32_t view);
int lumi_vm_program_valid_shared(const lumi_address_bus *bus, uint32_t view);

/* Stock 0x08028A60. Copies the source view, up to 7200 byte writes, and sets
 * enabled even when the source size is zero. No validity check is implied.
 * Source pointer and destination size are read afresh at each copied byte.
 * Missing read/write callbacks: LUMI_KEYS_INVALID without effects.
 * The loader below also uses their common private algorithms. */
int lumi_vm_program_copy_shared(const lumi_address_bus *bus, uint32_t object, uint32_t view);

typedef struct {
    const lumi_config_shared_env *config;
    const lumi_store_shared_env *store;
    /* Explicit bindings to caller-owned source-built data. No proprietary
     * built-in program, default pointer, or synthetic success is supplied. */
    uint32_t program_name;
    uint32_t default_program;
    uint32_t default_capacity;
} lumi_vm_loader_shared_env;

/* Stock 0x0802D2E4: reset, lookup/validate/copy, exact slot switching and
 * nested UI, config repair and Nordic announcement. All modules use the same
 * live bus. Missing bindings/callbacks or different buses: INVALID, no effects.
 * Caller-local program views are snapshots, like stock's stack views; their
 * words are not invented writes to shared scratch RAM. */
int lumi_vm_load_program_shared(const lumi_vm_loader_shared_env *env, uint32_t object);

#ifdef __cplusplus
}
#endif
#endif
