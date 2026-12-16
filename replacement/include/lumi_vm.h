/* Stock's LittleFoot VM: the program object at 0x20001750 with its 8000
 * bytes of program, heap, stack and globals, the interpreter and event delivery
 * of the 2 kHz task (both phases), the program reset, loader and save, the glide
 * flush, the 105 natives, and the host packets (ROLI type 0x77) that write the
 * program and set the API mode and the config.
 *
 * The object is kept as stock's bytes: every pointer in it holds stock's 32-bit
 * address, and every access the VM makes goes to a stock address. Addresses of
 * state other modules hold reach that state: lumi_midi_in's RPN bytes and
 * topology request, the allocator in lumi_keys, lumi_midi_out's duplicate
 * filter, SysEx collector and glide records, lumi_config's sync and the chord
 * router's slots and slide values.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, F series):
 * - The stack pointer can leave the stack: a pop or return at the top leaves
 *   it above, a failed check leaves it there, a push below the limit still
 *   moves it, and pushMultiple0 with a negative count writes zeros below it
 *   unchecked. Later pushes write wherever it points.
 * - The heap byte ops reach any address below the heap end; the bit reader
 *   wraps.
 * - A setup that finds no handler leaves the context's end word holding a
 *   stale stack value; here it keeps its last value.
 * - Natives index the display, the glide records, the topology and the sensor
 *   values without bounds where stock does.
 * - Host packet fields read on past the packet, and a name of more than 33
 *   bytes runs past its buffer.
 *
 * Here LUMI_KEYS_UNSUPPORTED, stopping where it is with the work so far kept,
 * where stock reads or writes outside that state, calls through a pointer the
 * VM changed, or runs past a stack frame.
 */
#ifndef LUMI_VM_H
#define LUMI_VM_H

#include "lumi_chord.h"
#include "lumi_config.h"
#include "lumi_custom.h"
#include "lumi_fix.h"
#include "lumi_keys.h"
#include "lumi_midi_in.h"
#include "lumi_midi_out.h"
#include "lumi_store.h"
#include "lumi_topology.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_VM_OBJECT 0x20001750u /* stock's program object */
#define LUMI_VM_MEMORY 8000u       /* program, heap, stack and globals */
#define LUMI_VM_IMAGE 0x2A4Cu      /* the object's bytes up to the allocator */
#define LUMI_VM_DISPLAY 0x1FB4u    /* 24 x 2 ARGB words */
#define LUMI_VM_PIXELS 48
#define LUMI_VM_EVENTS 128
#define LUMI_VM_NATIVES 105
#define LUMI_VM_BUILTIN 0x08031B6Eu      /* the built-in program, read through the bus */
#ifndef LUMI_VM_BUILTIN_SIZE /* another program's size: build_application.py --program */
#define LUMI_VM_BUILTIN_SIZE 0x145Bu
#endif

/* What stock calls that lives elsewhere. */
typedef struct {
    void *context;
    /* TIM4 CNT (stock 0x40000824) at each read; the task has just set it to 0. */
    uint32_t (*timer)(void *context);
    /* Stock 0x0802C71C, after a Block Config load: the UI state (lumi_lighting_ui). */
    void (*ui_refresh)(void *context);
} lumi_vm_hooks;

/* What stock reads and changes besides the object. */
typedef struct {
    lumi_midi_out *out;
    const lumi_midi_out_config *route;
    lumi_chord *chord;
    lumi_config *config;
    lumi_keys *keys;                    /* the allocator and the key handler */
    lumi_sensor_pair *sides;            /* LUMI_SENSOR_KEYS: the last decoded pairs; the bend
                                         * records of channels 74..97 overlap them, as stock's */
    lumi_topology *topology;            /* also what a config broadcast reads */
    lumi_midi_in *in;                   /* the bytes it holds in the object, the LED commit */
    const lumi_midi_in_env *in_env;     /* sendMessageToBlock goes to its router; its bus
                                         * reads the built-in program and the version */
    lumi_store *store;
    const lumi_vm_hooks *hooks;
    uint32_t tick; /* stock 0x200102F8, ms */
} lumi_vm_env;

typedef struct {
    uint8_t image[LUMI_VM_IMAGE]; /* stock's bytes from the object on; those
                                   * lumi_midi_in holds are not used */
    /* 0x2000419E/F, the allocator's +2 and +3, and the padding bytes after it:
     * nothing but stray accesses reaches them. */
    uint8_t spare[14];
    uint8_t filter_gap[32];       /* 0x200041F6: only deassignChannel writes them */
    uint8_t seed[8];              /* 0x200042F0: getRandom's 48-bit seed */
    uint8_t glide_divider;        /* 0x20004384 */
    uint8_t api;                  /* 0x2000443C: a host program is in charge */
    uint8_t repaint;              /* 0x20000060: the LED task zeroes it */
    uint8_t scale_leds;           /* 0x2000FB00 */
    uint8_t power;                /* 0x2000FA88 */
    /* Not stock's: the context and the object's fields keep a run's
     * accesses inside the image (lumi_vm.c, fits()). */
    uint8_t sane;
#if !LUMI_FIX_NATIVE
    int16_t id[LUMI_VM_NATIVES];  /* the native table's ids, from stock's hash */
    /* The table's argument counts and return types, from the signatures. */
    uint8_t arguments[LUMI_VM_NATIVES];
    uint8_t returns[LUMI_VM_NATIVES];
#else
    /* c2.2.0: no VM, so no native table. The owner's program runs natively (src/lumi_custom.c)
     * on this state; the image keeps the VM's display, events and flags, which the other
     * modules read. */
    lumi_custom custom;
#endif
} lumi_vm;

/* Stock's state after its constructors, before they load the program
 * (lumi_vm_load does that, as stock's do).
 */
void lumi_vm_init(lumi_vm *vm);

/* Stock 0x08025DE6: the id of a function name. */
int16_t lumi_vm_hash(const char *name);

/* Each of the following returns LUMI_KEYS_OK, LUMI_KEYS_UNSUPPORTED (above),
 * or LUMI_KEYS_INVALID for a NULL pointer, with nothing done.
 */

/* Stock 0x0802C494: queues an event for the program. */
int lumi_vm_queue(lumi_vm *vm, uint32_t id, uint32_t a, uint32_t b, uint32_t c);

/* lumi_vm_queue as the other modules take it: context is the lumi_vm.
 * lumi_vm_events binds it; a static lumi_event_queue can name it. */
void lumi_vm_event_push(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c);
void lumi_vm_events(lumi_vm *vm, lumi_event_queue *events);

/* The VM part of stock's 2 kHz task (0x0802D530 to the glide flush), which
 * runs on every call whatever the phase toggle: runs, initialise/v, events,
 * repaint/v, the autosave and the glide flush. The caller has set TIM4 CNT to
 * 0 (0x0802D4FC) and toggles the phase after it.
 */
int lumi_vm_task(lumi_vm *vm, const lumi_vm_env *env);

/* Stock 0x08028964. */
int lumi_vm_reset(lumi_vm *vm, const lumi_vm_env *env);

/* Stock 0x0802D2E4: the stored program, else the built-in one. */
int lumi_vm_load(lumi_vm *vm, const lumi_vm_env *env);

/* lumi_vm_load at start-up, with the same accesses outside the image: the
 * built-in program's bytes from builtin (LUMI_VM_BUILTIN_SIZE bytes, those at
 * LUMI_VM_BUILTIN), and the stored program's read from store_flash (the Block
 * Config sectors, at LUMI_STORE_BASE) as stock's ldrb and ldrh. NULL: the
 * buses, as lumi_vm_load.
 */
int lumi_vm_boot_load(lumi_vm *vm, const lumi_vm_env *env, const uint8_t *builtin,
                      const volatile uint8_t *store_flash);

/* Stock 0x0802D05C. */
int lumi_vm_save(lumi_vm *vm, const lumi_vm_env *env);

/* Stock's host packet decoder 0x0802E17C. message: length bytes; stock reads
 * on past them, here up to readable bytes from message (at least length:
 * LUMI_KEYS_INVALID otherwise, as for a NULL message).
 */
int lumi_vm_packet(lumi_vm *vm, const lumi_vm_env *env, const uint8_t *message, uint16_t length,
                   uint32_t readable);

#ifdef __cplusplus
}
#endif

#endif
