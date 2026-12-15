/* Stock 1.3.9's global constructor, not the walk of the constructor arrays.
 * The address bus preserves untouched RAM and the widths/order of direct
 * accesses, including redundant writes. Callees are explicit role-based
 * hooks: this is constructor orchestration, not integrated application glue.
 * See docs/STM32_CONTRACT.md section 3 and rea/stm32-asm/constructor-notes.md.
 */
#ifndef LUMI_CONSTRUCT_H
#define LUMI_CONSTRUCT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CONSTRUCT_NATIVES 105
#define LUMI_CONSTRUCT_DRIVERS 10

typedef enum {
    LUMI_CONSTRUCT_HANDLER,
    LUMI_CONSTRUCT_SOUNDING,
    LUMI_CONSTRUCT_FILL,
    LUMI_CONSTRUCT_TOPOLOGY_RECORD,
    LUMI_CONSTRUCT_FILTER_CHANNEL,
    LUMI_CONSTRUCT_STORE,
    LUMI_CONSTRUCT_SECTOR_BLANK,
    LUMI_CONSTRUCT_SECTOR_ERASE,
    LUMI_CONSTRUCT_REGISTER,
    LUMI_CONSTRUCT_PROGRAM_LOAD,
    LUMI_CONSTRUCT_UI,
    LUMI_CONSTRUCT_KEY
} lumi_construct_call;

typedef struct {
    uint32_t name, function;
} lumi_construct_native;

/* All image-specific code/data pointers come from the caller's source-built
 * image. None defaults to an address in the proprietary application. The RAM
 * object addresses retain stock's layout, like the VM's address bus.
 */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address, unsigned int size);
    void (*write)(void *context, uint32_t address, unsigned int size, uint32_t value);
    /* Only the documented arguments are meaningful (the rest are zero):
     * HANDLER/SOUNDING/TOPOLOGY_RECORD/PROGRAM_LOAD: a = object;
     * FILL: a = destination, b = byte, c = length, returns destination;
     * FILTER_CHANNEL/KEY: a = object, b = index;
     * STORE: no args, returns singleton; SECTOR_BLANK: a = index, nonzero
     * means blank; SECTOR_ERASE: a = singleton, b = index;
     * REGISTER: a = record, b = name, c = function; UI: no args.
     * Callees must obey their native contracts, including RAM effects. No
     * silent fallback is provided. No hook here authorizes device access.
     */
    uint32_t (*call)(void *context, lumi_construct_call role, uint32_t a, uint32_t b, uint32_t c);
    uint32_t clock, usb_callback, api, native_records;
    uint32_t key_header_source, store_signature;
    const lumi_construct_native *natives; /* exactly LUMI_CONSTRUCT_NATIVES */
    const uint32_t *driver_vtables;       /* exactly LUMI_CONSTRUCT_DRIVERS */
} lumi_construct_env;

/* Stock 0x0802EA8C..0x0802FB9F. Returns LUMI_KEYS_OK, or
 * LUMI_KEYS_INVALID without effects for a missing callback/table. The guard's
 * low bit skips registration; neither other initialisation nor loading is
 * skipped. No CPU-register/stack or callee-body equivalence is implied.
 */
int lumi_construct(const lumi_construct_env *env);

#ifdef __cplusplus
}
#endif

#endif
