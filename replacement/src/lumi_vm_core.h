/* Private to the VM's sources (lumi_vm.c, lumi_vm_natives.c, lumi_vm_packet.c):
 * one call's state, and stock's memory as the VM reaches it, by stock address.
 */
#ifndef LUMI_VM_CORE_H
#define LUMI_VM_CORE_H

#include "lumi_vm.h"

#define VM_C 0x20003750u       /* stock's VM context */
#define VM_MAP_END 0x20004450u /* the map: [LUMI_VM_OBJECT, VM_MAP_END), and VM_SIDES */
#define VM_TABLE 0x20011CA8u   /* stock's native table, 12-byte records */

/* The context's fields, from VM_C. */
#define CTX_OBJECT 0x78u
#define CTX_PC 0x7Cu           /* 0: idle */
#define CTX_END 0x80u
#define CTX_BASE 0x84u         /* jump targets are base + offset */
#define CTX_HEAP 0x88u
#define CTX_SP 0x8Cu           /* full descending */
#define CTX_LIMIT 0x90u
#define CTX_TOP 0x94u
#define CTX_GLOBALS 0x98u
#define CTX_HEAP_SIZE 0x9Cu    /* u16 */
#define CTX_SIZE 0x9Eu         /* u16 */
#define CTX_GLOBAL_COUNT 0xA0u /* u16 */
#define CTX_TOS 0xA4u
#define CTX_ERROR 0xA8u        /* u8 */
#define CTX_MS 0xACu           /* the tick at the last setup */
#define CTX_HEAD 0xB0u         /* u8, the event queue's */
#define CTX_COUNT 0xB1u        /* u8 */

/* The object's fields, from LUMI_VM_OBJECT. */
#define OBJ_HEADER 0x1F40u     /* the program header's address; with OBJ_BUFFER, the size view */
#define OBJ_BUFFER 0x1F44u
#define OBJ_TABLE 0x1F48u
#define OBJ_NATIVES 0x1F4Cu
#define OBJ_CONTEXT 0x1F50u    /* r0 of every native */
#define OBJ_HEAP 0x1F54u       /* 0: the program is not prepared */
#define OBJ_HEAP_END 0x1F58u
#define OBJ_STACK 0x1F5Cu
#define OBJ_GLOBALS 0x1F60u
#define OBJ_HEAP_SIZE 0x1F64u  /* u16 */

/* Other stock state in the map. */
#define VM_SLOT 0x200036B6u    /* the Block Config slot */
#define VM_SEQUENCE 0x20003700u /* u32: the host's last program write */
#define VM_DISPLAY 0x20003704u
#define VM_AUTO_ROTATE 0x200037C4u
#define VM_EVENTS 0x20003804u  /* 128 x {a, b, c, u8 id} */
#define IN_TOPOLOGY_DUE 0x20004004u /* lumi_midi_in's topology request */
#define VM_SAVE_BLOCK 0x20004005u
#define VM_CHANGED 0x20004008u /* u32: the tick of the last program change or host ping */
/* Three halfwords the reset and the host packets' end set: the sequence
 * (0xFFFF none), a count capped at 10, and 300. Nothing in the VM reads them.
 */
#define VM_ACK 0x2000400Cu
#define VM_ENABLED 0x20004012u
#define VM_INIT 0x20004013u    /* initialise/v is due */
#define VM_DIRTY 0x20004014u   /* the program differs from the stored one */
#define VM_POWER_DONE 0x20004015u
#define VM_BUTTON_DONE 0x20004016u
#define VM_PRESSURE 0x20004018u /* the pressure map: u16 count, values, decays, colours */
#define VM_ALLOCATOR 0x2000419Cu
#define VM_FILTER 0x200041C4u
#define VM_SEED 0x200042F0u
#define VM_SYNC_INDEX 0x200042F8u
#define VM_SYNC_DUE 0x200042FCu
#define VM_SYNC 0x20004300u
#define VM_BENDS 0x20004304u   /* 16 x {s32 remaining, u16 current, u16 target} */
#define VM_GLIDE 0x20004384u
#define VM_ROUTER 0x20004388u
#define VM_SLOTS 0x20004390u
#define VM_SLIDE 0x20004420u
#define VM_API 0x2000443Cu
#define VM_SENDER 0x20004440u
#define VM_SIDES 0x20004554u   /* past the map: 24 first sides, then 24 second sides */

typedef struct {
    lumi_vm *vm;
    const lumi_vm_env *env;
    int status; /* LUMI_KEYS_OK until stock does something not modelled */
    lumi_midi_out_config route;
    /* Where a program load reads without the buses (lumi_vm_boot_load);
     * NULL from lumi_vm_begin. */
    const uint8_t *builtin;
    const volatile uint8_t *store_flash;
    /* env->topology's image and its record count, from lumi_vm_begin. */
    const uint8_t *topology;
    const uint8_t *records;
    lumi_midi_out_inputs route_inputs; /* valid throughout this call's nested sends */
} lumi_vm_call;

/* The call on vm with env; 0 for a NULL anywhere but the cluster's blocks. */
int lumi_vm_begin(lumi_vm_call *c, lumi_vm *vm, const lumi_vm_env *env);

/* ARM's integer operations. */

static inline int32_t lumi_vm_s8(uint32_t value)
{
    value &= 0xFF;
    return value < 0x80 ? (int32_t)value : (int32_t)value - 0x100;
}

static inline int32_t lumi_vm_s16(uint32_t value)
{
    value &= 0xFFFF;
    return value < 0x8000 ? (int32_t)value : (int32_t)value - 0x10000;
}

static inline int32_t lumi_vm_signed(uint32_t value)
{
    return value < 0x80000000u ? (int32_t)value : -(int32_t)~value - 1;
}

/* A register-specified LSL: the amount's low byte, 0 from 32 on. */
static inline uint32_t lumi_vm_lsl(uint32_t value, uint32_t amount)
{
    amount &= 0xFF;
    return amount < 32 ? value << amount : 0;
}

/* A register-specified ASR: the amount's low byte, the sign from 32 on. */
static inline uint32_t lumi_vm_asr(uint32_t value, uint32_t amount)
{
    uint32_t sign = value & 0x80000000u ? 0xFFFFFFFFu : 0;

    amount &= 0xFF;
    if (amount >= 32)
        return sign;
    return amount == 0 ? value : value >> amount | sign << (32 - amount);
}

/* SDIV with CCR.DIV_0_TRP clear: by 0 gives 0, INT_MIN / -1 gives INT_MIN. */
static inline uint32_t lumi_vm_sdiv(uint32_t x, uint32_t y)
{
    if (y == 0)
        return 0;
    if (x == 0x80000000u && y == 0xFFFFFFFFu)
        return x;
    return (uint32_t)((int32_t)x / (int32_t)y);
}

/* The map. Reads of size 1, 2 or 4 bytes, little-endian, at any alignment;
 * a write changes nothing unless every byte is modelled. Outside the map, or
 * once the call has failed, reads give 0 and writes do nothing, and the call
 * becomes LUMI_KEYS_UNSUPPORTED.
 */
uint32_t lumi_vm_get(lumi_vm_call *c, uint32_t address, unsigned int size);
void lumi_vm_set(lumi_vm_call *c, uint32_t address, uint32_t value, unsigned int size);

/* Marks the call LUMI_KEYS_UNSUPPORTED; 0. */
int lumi_vm_unsupported(lumi_vm_call *c);

/* Another module's result: LUMI_KEYS_UNSUPPORTED stops the call. */
void lumi_vm_result(lumi_vm_call *c, int status);

/* The context's fields are plain image bytes (the map's second run, below the object's
 * input fields), so they are read and written in place: with the call's status test and,
 * for the fields fits() reads, the write's clearing of vm->sane that lumi_vm_set() does.
 */
/* A word at any alignment, as the Cortex-M4's LDR and STR take it. */
typedef uint32_t __attribute__((may_alias, aligned(1))) lumi_vm_any32;

static inline uint32_t lumi_vm_ctx(lumi_vm_call *c, uint32_t field)
{
    if (c->status != LUMI_KEYS_OK)
        return 0;
    return *(const lumi_vm_any32 *)(c->vm->image + (VM_C - LUMI_VM_OBJECT) + field);
}

static inline void lumi_vm_set_ctx(lumi_vm_call *c, uint32_t field, uint32_t value)
{
    if (c->status != LUMI_KEYS_OK)
        return;
    *(lumi_vm_any32 *)(c->vm->image + (VM_C - LUMI_VM_OBJECT) + field) = value;
    if (field + 4 > CTX_OBJECT && field < CTX_GLOBAL_COUNT + 2)
        c->vm->sane = 0;
}

/* The router config with the master flag and USB port 0's range as the
 * topology has them now, and the slide CC, octave, transpose and topology
 * octave (configs 6, 4, 5, 8) as the table has them.
 */
const lumi_midi_out_config *lumi_vm_route(lumi_vm_call *c);

/* The common note sender used by LittleFoot and the live key task. Generated
 * chord CCs bypass the raw sender, while notes retain it. */
void lumi_vm_note(lumi_vm_call *c, uint8_t status, uint8_t channel, uint8_t note, uint8_t velocity);

/* lumi_config's env as the VM's sends see it, but with no topology: the VM passes
 * the topology itself (lumi_config_set_cluster(), lumi_config_apply()). */
void lumi_vm_config_env(lumi_vm_call *c, lumi_config_env *env);

/* Stock 0x08026F20: the display to the LED colours. */
void lumi_vm_commit(lumi_vm_call *c);

/* Stock 0x08026F7C(on): power saving to the Nordic. */
void lumi_vm_power(lumi_vm_call *c, uint32_t on);

/* Stock 0x0802703C: text in a log packet to the router. */
void lumi_vm_log(lumi_vm_call *c, const char *text);

/* Stock 0x080292C8: the program prepared, a call of the named function set up;
 * 1 when it can run.
 */
int lumi_vm_setup(lumi_vm_call *c, const char *name);

/* Stock 0x0802C494 inside a call. */
void lumi_vm_push_event(lumi_vm_call *c, uint32_t id, uint32_t a, uint32_t b, uint32_t d);

/* Stock 0x08028964, 0x08028A14, 0x0802D05C, 0x0802D2E4 and 0x0802E0D8. */
void lumi_vm_reset_program(lumi_vm_call *c);
void lumi_vm_write_byte(lumi_vm_call *c, uint32_t offset, uint32_t value);
void lumi_vm_save_program(lumi_vm_call *c);
void lumi_vm_load_program(lumi_vm_call *c);
void lumi_vm_factory_reset(lumi_vm_call *c);

#if LUMI_FIX_NATIVE
/* c2.2.0 (docs/fixes/v2-6.md): no VM. lumi_native.c keeps the calls above; lumi_custom.c is
 * the owner's program, its handlers run where the VM ran them. */

/* What the VM did after a handler: the error logged with a host in charge, the display
 * committed. */
void lumi_native_after(lumi_vm_call *c);
/* A key's event (id 9..12: strike, press, move, lift) straight to the program, when the queue
 * would deliver it next; 1 when it did, 0 to queue it. */
int lumi_native_key(lumi_vm_call *c, uint32_t id, uint32_t key, uint32_t b, uint32_t d);

void lumi_custom_initialise(lumi_vm_call *c);
void lumi_custom_repaint(lumi_vm_call *c);
void lumi_custom_button(lumi_vm_call *c, uint32_t index, int down);
void lumi_custom_key(lumi_vm_call *c, uint32_t id, uint32_t key, uint32_t b, uint32_t d);
#endif

/* lumi_vm_natives.c: the natives in stock's table order. */
const char *lumi_vm_native_name(unsigned int index);
/* A native's result (r0), with the arguments at sp: args, never NULL, the
 * image bytes from sp on, which hold them all (the fast loop's case), or the
 * words the native reads (lumi_vm_native_checked()).
 */
typedef uint32_t lumi_vm_native_call(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args);
typedef struct {
    const char *name;
    lumi_vm_native_call *call;
} lumi_vm_native;
extern const lumi_vm_native lumi_vm_natives[LUMI_VM_NATIVES];
/* The slow path's call of native index, its arguments at sp read through the map. */
uint32_t lumi_vm_native_checked(lumi_vm_call *c, unsigned int index, uint32_t context, uint32_t sp);

#endif
