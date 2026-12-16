/* The 105 natives of stock's table at 0x20011CA8 (rea/stm32-asm/vm-notes.md
 * section 9), in its order. Each reads its arguments, the words at sp + 4i,
 * where stock does. Stock reaches the object's state through the context it
 * passes, which a program can change: here that state is reached only through
 * the object itself, and a call reaching it through another context stops at
 * stock's first access.
 */
#include "lumi_fix.h"

/* c2.2.0 has no VM (LUMI_FIX_NATIVE): src/lumi_custom.c has its program's natives. */
#if !LUMI_FIX_NATIVE

#include "lumi_vm_core.h"

#include <stddef.h>

#include "lumi_argb.h"
#include "lumi_f32.h"
#include "lumi_fix.h"
#include "lumi_pace.h"
#include "lumi_packet.h"

/* The natives take stock's cycles on each path through pads (lumi_pace.h),
 * named from the native.
 */
#define PACE LUMI_PACE

/* A native's way out: value after the pad n_id. */
#define RETURN(id, value)                                                                                    \
    do {                                                                                                     \
        uint32_t paced_ = (value);                                                                           \
        PACE(n_##id);                                                                                        \
        return paced_;                                                                                       \
    } while (0)

/* Topology image offsets stock reads that lumi_topology.h does not name. */
#define BATTERY 0x15u          /* record: u8, percent */
#define PORT_TO_MASTER 0x16u   /* record: u8 */
#define CLUSTER_ACTIVE 0xBE8u  /* u8 */
#define CLUSTER_INDEX 0xBECu   /* words, by record 0's index byte */
#define CLUSTER_WIDTH 0xD30u
#define CLUSTER_HEIGHT 0xD34u
#define CLUSTER_X 0xD38u
#define CLUSTER_Y 0xD3Cu
#define CLUSTER_MASTER 0xD40u  /* u8 */
#define CLUSTER_BLOCK 0xD48u   /* words */
#define CLUSTER_BLOCKS 64u

static int ok(const lumi_vm_call *c)
{
    return c->status == LUMI_KEYS_OK;
}

static uint32_t unsupported(lumi_vm_call *c)
{
    lumi_vm_unsupported(c);
    return 0;
}

/* Whether the call goes on to stock's state reached through context. */
static inline __attribute__((always_inline)) int reach(lumi_vm_call *c, uint32_t context)
{
    if (!ok(c))
        return 0;
    return context == LUMI_VM_OBJECT || lumi_vm_unsupported(c);
}

/* The call at a native's first access, after its reads of args: OK where args
 * is direct, as both callers check before calling a native.
 */
static inline __attribute__((always_inline)) int ok_first(const lumi_vm_call *c, const uint8_t *args)
{
    return args != NULL || ok(c);
}

/* reach() at a native's first access. */
static inline __attribute__((always_inline)) int reach_first(lumi_vm_call *c, uint32_t context, const uint8_t *args)
{
    return ok_first(c, args) && (context == LUMI_VM_OBJECT || lumi_vm_unsupported(c));
}

static uint32_t get8(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 1);
}

static uint32_t get16(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 2);
}

static uint32_t get32(lumi_vm_call *c, uint32_t address)
{
    return lumi_vm_get(c, address, 4);
}

static void set8(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 1);
}

static void set16(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 2);
}

static void set32(lumi_vm_call *c, uint32_t address, uint32_t value)
{
    lumi_vm_set(c, address, value, 4);
}

typedef uint32_t __attribute__((may_alias, aligned(1))) any32;
typedef uint16_t __attribute__((may_alias, aligned(1))) any16;
typedef int16_t __attribute__((may_alias, aligned(1))) anys16;

/* Stock's bytes from address on where the image holds them all
 * (lumi_vm.h), apart from every field fits() reads: the display and the
 * pressure map. The map's accessors reach them the same way.
 */
static uint8_t *image(lumi_vm_call *c, uint32_t address)
{
    return &c->vm->image[address - LUMI_VM_OBJECT];
}

/* Argument i, the word at sp + 4i: from args (lumi_vm_core.h), which a
 * native has (DIRECT), or through the map in the slow path's copies of the
 * natives that read as they go (BOTH_WAYS), which have NULL.
 */
static inline __attribute__((always_inline)) uint32_t arg(lumi_vm_call *c, uint32_t sp, const uint8_t *args,
                                                          unsigned int i)
{
    return args != NULL ? *(const any32 *)(args + 4 * i) : get32(c, sp + 4 * i);
}

/* Argument i's low byte, where stock reads only that. */
static inline __attribute__((always_inline)) uint32_t arg8(lumi_vm_call *c, uint32_t sp, const uint8_t *args,
                                                           unsigned int i)
{
    return args != NULL ? args[4 * i] : get8(c, sp + 4 * i);
}

static inline __attribute__((always_inline)) float argf(lumi_vm_call *c, uint32_t sp, const uint8_t *args,
                                                        unsigned int i)
{
    return lumi_vfp_float(arg(c, sp, args, i));
}

/* A native: args is not NULL, so its reads are direct. */
#define DIRECT __attribute__((nonnull(4)))

/* A native whose reads depend on what it reads or follow what it does, from
 * name_body: the native, and name_checked, which the slow path calls
 * (lumi_vm_native_checked()).
 */
#define BOTH_WAYS(name)                                                                              \
    static DIRECT uint32_t name(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args) \
    {                                                                                                \
        return name##_body(c, context, sp, args);                                                    \
    }                                                                                                \
    static uint32_t name##_checked(lumi_vm_call *c, uint32_t context, uint32_t sp)                   \
    {                                                                                                \
        return name##_body(c, context, sp, NULL);                                                    \
    }

/* The topology image's little-endian field at offset. */
static uint32_t topology_get(lumi_vm_call *c, uint32_t offset, unsigned int size)
{
    const uint8_t *at = c->topology + offset;

    if (offset > LUMI_TOPOLOGY_SIZE - size)
        return unsupported(c); /* past the topology */
    return size == 4 ? *(const any32 *)at : size == 2 ? *(const any16 *)at : *at;
}

static uint32_t records(lumi_vm_call *c)
{
    return *c->records;
}

/* Record 0's field: this block's. */
static uint32_t own(lumi_vm_call *c, uint32_t field, unsigned int size)
{
    return topology_get(c, LUMI_TOPOLOGY_RECORD + field, size);
}

/* Stock 0x0802B99C: the device byte of the record with this uid, else 0. */
static uint8_t device_of(lumi_vm_call *c, uint32_t uid)
{
    const uint8_t *record = lumi_topology_find(c->env->topology, uid);

    return record != NULL ? record[LUMI_TOPOLOGY_INDEX] : 0;
}

static DIRECT uint32_t nothing(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)c;
    (void)context;
    (void)sp;
    (void)args;
    RETURN(nothing, 0);
}

/* min/iii to mod/iii: ARM's integer and VFP results, NaN bits kept. */

static DIRECT uint32_t min_i(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1);

    (void)context;
    RETURN(min_i, lumi_vm_signed(a) >= lumi_vm_signed(b) ? b : a);
}

static DIRECT uint32_t min_f(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1);

    (void)context;
    RETURN(min_f, lumi_vfp_float(a) < lumi_vfp_float(b) ? a : b);
}

static DIRECT uint32_t max_i(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1);

    (void)context;
    RETURN(max_i, lumi_vm_signed(a) < lumi_vm_signed(b) ? b : a);
}

static DIRECT uint32_t max_f(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1);

    (void)context;
    RETURN(max_f, lumi_vfp_float(a) < lumi_vfp_float(b) ? b : a);
}

static DIRECT uint32_t clamp_i(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t lo = arg(c, sp, args, 0), hi = arg(c, sp, args, 1), v = arg(c, sp, args, 2);

    (void)context;
    if (lumi_vm_signed(v) < lumi_vm_signed(lo))
        RETURN(clamp_i, lo);
    RETURN(clamp_i_2, lumi_vm_signed(v) >= lumi_vm_signed(hi) ? hi : v);
}

static DIRECT uint32_t clamp_f(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t lo = arg(c, sp, args, 0), hi = arg(c, sp, args, 1), v = arg(c, sp, args, 2);

    (void)context;
    if (lumi_vfp_float(v) < lumi_vfp_float(lo))
        RETURN(clamp_f, lo);
    RETURN(clamp_f_2, lumi_vfp_float(v) > lumi_vfp_float(hi) ? hi : v);
}

static DIRECT uint32_t abs_i(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0);

    (void)context;
    RETURN(abs_i, lumi_vm_signed(a) < 0 ? 0u - a : a);
}

static DIRECT uint32_t abs_f(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0);

    (void)context;
    RETURN(abs_f, lumi_vfp_float(a) < 0.0f ? a ^ 0x80000000u : a); /* VNEG */
}

static DIRECT uint32_t map_5(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    float v = argf(c, sp, args, 0), from = argf(c, sp, args, 1), to = argf(c, sp, args, 2), low = argf(c, sp, args, 3);
    float high = argf(c, sp, args, 4), range = lumi_vfp_sub(to, from);

    (void)context;
    if (range == 0.0f)
        RETURN(map_5, arg(c, sp, args, 3));
    RETURN(map_5_2, lumi_vfp_bits(
        lumi_vfp_add(low, lumi_vfp_div(lumi_vfp_mul(lumi_vfp_sub(high, low), lumi_vfp_sub(v, from)), range))));
}

static DIRECT uint32_t map_3(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    float v = argf(c, sp, args, 0), from = argf(c, sp, args, 1), range = lumi_vfp_sub(argf(c, sp, args, 2), from);

    (void)context;
    if (range == 0.0f)
        RETURN(map_3, 0);
    RETURN(map_3_2, lumi_vfp_bits(lumi_vfp_add(lumi_vfp_div(lumi_vfp_sub(v, from), range), 0.0f)));
}

static DIRECT uint32_t mod_i(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1), m;

    (void)context;
    /* Fixed (F2): the dividend by a test, where stock's comes of what its divide gives for 0. */
    if (LUMI_FIX_F2 && b == 0)
        RETURN(mod_i, a);
    m = a - lumi_vm_sdiv(a, b) * b;
    RETURN(mod_i, lumi_vm_signed(m) < 0 ? m + b : m);
}

/* Stock 0x0802A240: JUCE's Random on the 48-bit seed. */
static uint32_t next_int(lumi_vm_call *c)
{
    any32 *at = (any32 *)c->vm->seed; /* VM_SEED's two words */
    uint64_t seed = (uint64_t)at[1] << 32 | at[0];
    uint32_t lo, hi;

    seed = seed * UINT64_C(0x5DEECE66D) + 11;
    lo = (uint32_t)seed;
    hi = (uint32_t)(seed >> 32) & 0xFFFF;
    at[0] = lo;
    at[1] = hi;
    return lo >> 16 | hi << 16;
}

static DIRECT uint32_t random_float(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)sp;
    (void)args;
    if (!reach_first(c, context, args))
        return 0;
    RETURN(random_float, lumi_vfp_bits(lumi_vfp_mul((float)next_int(c), lumi_vfp_float(0x2F800000u)))); /* 2^-32 */
}

static DIRECT uint32_t random_int(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t limit = arg(c, sp, args, 0);

    if (lumi_vm_signed(limit) <= 0 || !reach_first(c, context, args))
        RETURN(random_int, 0);
    RETURN(random_int_2, (uint32_t)((uint64_t)next_int(c) * limit >> 32));
}

/* Stock 0x08028244: value's digits in base, lowercase, then a NUL. */
static void format(char *text, uint32_t value, uint32_t base)
{
    char reversed[32];
    unsigned int n = 0;

    do {
        reversed[n++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value != 0);
    while (n != 0)
        *text++ = reversed[--n];
    *text = '\0';
}

/* Stock 0x0802703C, sent only while a host program is in charge. */
static uint32_t log_text(lumi_vm_call *c, uint32_t context, const uint8_t *args, const char *text)
{
    if (reach_first(c, context, args) && c->vm->api != 0)
        lumi_vm_log(c, text);
    return 0;
}

static DIRECT uint32_t log_int(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t v = arg(c, sp, args, 0);
    char text[12];

    if (lumi_vm_signed(v) < 0) {
        text[0] = '-';
        format(text + 1, 0u - v, 10);
    } else {
        format(text, v, 10);
    }
    RETURN(log_int, log_text(c, context, args, text));
}

static DIRECT uint32_t log_hex(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    char text[12];

    format(text, arg(c, sp, args, 0), 16);
    RETURN(log_hex, log_text(c, context, args, text));
}

static uint32_t serial(lumi_vm_call *c, uint32_t address)
{
#ifdef LUMI_DEVICE
    (void)c;
    return *(const volatile uint8_t *)(uintptr_t)address; /* the installed metadata, as the bus reads it */
#else
    const lumi_midi_in_bus *bus = c->env->in_env->bus;

    return bus->read(bus->context, address, 1) & 0xFF;
#endif
}

/* Stock 0x08025D24: the decimal digits from *at on, which it passes. */
static __attribute__((noinline)) uint32_t parse_decimal(lumi_vm_call *c, uint32_t *at)
{
    uint32_t x = 0, d;

    while ((d = (serial(c, *at) - '0') & 0xFF) <= 9) {
        PACE(pd_digit);
        ++*at;
        x = 10 * x + d;
    }
    PACE(pd_end);
    return x;
}

/* Stock 0x08029D40: the version in the serial's text, and a checksum of its 20 bytes. */
static DIRECT uint32_t firmware_version(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t at = LUMI_MIDI_IN_SERIAL, x = parse_decimal(c, &at), sum = 20, i;

    (void)context;
    (void)sp;
    (void)args;
    if (serial(c, at) == '.') {
        ++at;
        x = (x << 8) + parse_decimal(c, &at);
        if (serial(c, at) == '.') {
            PACE(fv_two);
            ++at;
            x = parse_decimal(c, &at) + (x << 8);
        } else {
            PACE(fv_one);
        }
    } else {
        PACE(fv_none);
    }
    x <<= 8;
    for (i = 0; i < 20; ++i)
        sum = ((sum >> 7 | sum << 1) ^ serial(c, LUMI_MIDI_IN_SERIAL + i)) & 0xFF;
    RETURN(firmware_version, x + (sum & 0x7F));
}

static DIRECT uint32_t milliseconds(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(milliseconds, c->env->tick);
}

static DIRECT uint32_t time_in_call(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t tick = c->env->tick;

    (void)sp;
    (void)args;
    if (!reach_first(c, context, args))
        return 0;
    RETURN(time_in_call, tick - *(const any32 *)image(c, VM_C + CTX_MS));
}

/* Stock 0x080223E0 and 0x0802241C: the battery fields once there are records
 * or the host has sent settings.
 */
static int battery_known(lumi_vm_call *c)
{
    return records(c) != 0 || c->env->in->settings_changed != 0;
}

static DIRECT uint32_t battery_level(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    if (!battery_known(c))
        RETURN(battery_level, lumi_vfp_bits(0.5f));
    RETURN(battery_level_2, lumi_vfp_bits(lumi_vfp_div((float)own(c, BATTERY, 1), 100.0f)));
}

static DIRECT uint32_t battery_charging(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(battery_charging, battery_known(c) ? own(c, LUMI_TOPOLOGY_FLAGS, 1) : c->env->in->settings_changed);
}

static DIRECT uint32_t master_block(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(master_block, records(c) != 0 ? own(c, LUMI_TOPOLOGY_MASTER, 1) : 0);
}

static DIRECT uint32_t connected_to_host(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(connected_to_host, records(c) != 0 ? own(c, LUMI_TOPOLOGY_USB, 1) : 0);
}

static DIRECT uint32_t blocks_in_topology(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(blocks_in_topology, records(c));
}

static DIRECT uint32_t block_for_index(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t i = arg(c, sp, args, 0) & 0xFF;

    (void)context;
    if (i >= records(c))
        RETURN(block_for_index, 0);
    RETURN(block_for_index_2, topology_get(c, LUMI_TOPOLOGY_RECORD + LUMI_TOPOLOGY_RECORD_SIZE * i + LUMI_TOPOLOGY_UID, 4));
}

static DIRECT uint32_t block_on_port(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t port = arg(c, sp, args, 0) & 0xFF;

    (void)context;
    RETURN(block_on_port, port < LUMI_TOPOLOGY_PORTS ? own(c, LUMI_TOPOLOGY_PORT + 4 * port, 4) : 0);
}

static DIRECT uint32_t port_to_master(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(port_to_master, own(c, PORT_TO_MASTER, 1));
}

/* Stock 0x08026E88: the type of the block with this uid by its serial's prefix. */
static DIRECT uint32_t block_type(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    static const char prefixes[9][4] = {"LPB", "LPM", "LIC", "LOC", "DCB", "TCB", "SBB", "LPX", "LKB"};
    const uint8_t *record;
    uint32_t uid = arg(c, sp, args, 0), i;

    (void)context;
    if (!ok_first(c, args) || (record = lumi_topology_find(c->env->topology, uid)) == NULL)
        RETURN(block_type, 0);
    for (i = 0; i < 9; ++i)
        if (record[0] == (uint8_t)prefixes[i][0] && record[1] == (uint8_t)prefixes[i][1] &&
            record[2] == (uint8_t)prefixes[i][2])
            RETURN(block_type_2, i < 2 ? 1 : i);
    RETURN(block_type_3, 0);
}

/* Stock 0x08027E00: a packet of type 3 to the block, into MIDI input's router
 * as from USB. Nothing to no block or to this one.
 */
static DIRECT uint32_t message_to_block(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t block = arg(c, sp, args, 0), a = arg(c, sp, args, 1), b = arg(c, sp, args, 2), d = arg(c, sp, args, 3);
    lumi_packet packet;

    (void)context;
    if (!ok_first(c, args) || block == 0 || (records(c) != 0 && block == own(c, LUMI_TOPOLOGY_UID, 4)))
        RETURN(message_to_block, 0);
    lumi_packet_begin(&packet, device_of(c, block));
    if (lumi_packet_room(&packet, 0x67)) {
        lumi_packet_bits(&packet, 3, 7);
        lumi_packet_bits(&packet, a, 32);
        lumi_packet_bits(&packet, b, 32);
        lumi_packet_bits(&packet, d, 32);
    }
    lumi_packet_finish(&packet);
    if (ok(c))
        lumi_vm_result(c, lumi_midi_in_route(c->env->in, 1, packet.data, lumi_packet_length(&packet),
                                             c->env->in_env));
    RETURN(message_to_block_2, 0);
}

/* Stock 0x08027D94: a timed packet of type 0x28 to the router. */
static DIRECT uint32_t message_to_host(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t a = arg(c, sp, args, 0), b = arg(c, sp, args, 1), d = arg(c, sp, args, 2);
    lumi_packet packet;

    (void)context;
    if (!ok_first(c, args))
        return 0;
    lumi_packet_begin_timed(&packet, 0, c->env->in->device);
    if (lumi_packet_room(&packet, 0x67)) {
        lumi_packet_bits(&packet, 0x28, 7);
        lumi_packet_bits(&packet, a, 32);
        lumi_packet_bits(&packet, b, 32);
        lumi_packet_bits(&packet, d, 32);
    }
    lumi_packet_finish(&packet);
    lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), packet.data,
                                          lumi_packet_length(&packet)));
    RETURN(message_to_host, 0);
}

static DIRECT uint32_t horizontal_distance(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(horizontal_distance, topology_get(c, LUMI_TOPOLOGY_OFFSET_X, 4));
}

static DIRECT uint32_t vertical_distance(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(vertical_distance, topology_get(c, LUMI_TOPOLOGY_OFFSET_Y, 4));
}

static DIRECT uint32_t angle_from_master(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(angle_from_master, own(c, LUMI_TOPOLOGY_ROTATION, 2));
}

static DIRECT uint32_t set_auto_rotate(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t on = arg(c, sp, args, 0) != 0;

    if (reach_first(c, context, args))
        *image(c, VM_AUTO_ROTATE) = (uint8_t)on;
    RETURN(set_auto_rotate, 0);
}

static DIRECT uint32_t cluster_index(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(cluster_index, topology_get(c, CLUSTER_INDEX + 4 * own(c, LUMI_TOPOLOGY_INDEX, 1), 4));
}

static DIRECT uint32_t cluster_width(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(cluster_width, topology_get(c, CLUSTER_WIDTH, 4));
}

static DIRECT uint32_t cluster_height(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(cluster_height, topology_get(c, CLUSTER_HEIGHT, 4));
}

static DIRECT uint32_t cluster_x(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(cluster_x, topology_get(c, CLUSTER_X, 4));
}

static DIRECT uint32_t cluster_y(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(cluster_y, topology_get(c, CLUSTER_Y, 4));
}

static DIRECT uint32_t blocks_in_cluster(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(blocks_in_cluster, topology_get(c, LUMI_TOPOLOGY_BLOCKS, 4));
}

static DIRECT uint32_t block_in_cluster(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t i = arg(c, sp, args, 0) & 0xFF;

    (void)context;
    /* Fixed (F6): 0 past the cluster's block ids, where stock reads on into the records. */
    if (LUMI_FIX_F6 && i >= CLUSTER_BLOCKS)
        RETURN(block_in_cluster, 0);
    RETURN(block_in_cluster, topology_get(c, CLUSTER_BLOCK + 4 * i, 4));
}

static DIRECT uint32_t master_in_cluster(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    (void)sp;
    (void)args;
    RETURN(master_in_cluster, topology_get(c, CLUSTER_MASTER, 1));
}

/* Stock 0x08026F64. */
static DIRECT uint32_t set_clustering_active(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint8_t *active = &c->env->topology->image[CLUSTER_ACTIVE];
    uint32_t on = arg(c, sp, args, 0) != 0;

    (void)context;
    if (ok_first(c, args) && *active != on) {
        *active = (uint8_t)on;
        if (lumi_topology_recompute(c->env->topology) != LUMI_KEYS_OK)
            lumi_vm_unsupported(c);
    }
    RETURN(set_clustering_active, 0);
}

static DIRECT uint32_t make_argb(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t colour = 0, v, i;

    (void)context;
    for (i = 0; i < 4; ++i) {
        v = arg(c, sp, args, i);
        colour = colour << 8 | (v > 255 ? 255 : v);
    }
    RETURN(make_argb, colour);
}

/* Stock 0x080234A0. */
static __attribute__((noinline)) uint32_t vm_blend(uint32_t base, uint32_t overlay)
{
    if (base >> 24 == 0) {
        PACE(bl_bare);
        return overlay;
    }
    PACE(bl_mix);
    return lumi_argb_blend(base, overlay);
}

static DIRECT uint32_t blend_argb(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t base = arg(c, sp, args, 0);

    (void)context;
    RETURN(blend_argb, vm_blend(base, arg(c, sp, args, 1)));
}

/* The display word of pixel x, y: every caller keeps x to 23 and y to 1. */
static any32 *pixel(lumi_vm_call *c, uint32_t x, uint32_t y)
{
    return (any32 *)image(c, VM_DISPLAY + 4 * (x + 24 * y));
}

/* After a failure, fillRect's next pixels fail again: no change. */
static void fill_pixel(lumi_vm_call *c, uint32_t context, const uint8_t *args, uint32_t colour, uint32_t x,
                       uint32_t y)
{
    if (reach_first(c, context, args)) {
        *pixel(c, x, y) = colour | 0xFF000000u;
        PACE(fill_pixel);
    }
}

/* The display where the native reaches it, else NULL: reach() without its
 * failure, which comes where stock first writes a pixel (blend_at()). Found
 * once a call, after the arguments.
 */
static any32 *display_for(lumi_vm_call *c, uint32_t context, const uint8_t *args)
{
    return ok_first(c, args) && context == LUMI_VM_OBJECT ? (any32 *)image(c, VM_DISPLAY) : NULL;
}

/* Stock 0x080236F0. */
static __attribute__((noinline)) void blend_pixel(any32 *display, uint32_t colour, uint32_t x, uint32_t y)
{
    any32 *at = &display[x + 24 * y];

    *at = vm_blend(*at, colour);
    PACE(bp_store);
}

/* blend_pixel() on the display display_for() gave, or reach()'s failure. */
static inline __attribute__((always_inline)) void blend_at(lumi_vm_call *c, uint32_t context, any32 *display,
                                                           uint32_t colour, uint32_t x, uint32_t y)
{
    if (display != NULL)
        blend_pixel(display, colour, x, y);
    else
        (void)reach(c, context);
}

/* Stock 0x08028AB6: rows 0 and 1 only. */
static __attribute__((noinline)) void blend_row(any32 *display, uint32_t colour, uint32_t x, uint32_t y)
{
    if (y <= 1) {
        PACE(bw_on);
        blend_pixel(display, colour, x, y);
    } else {
        PACE(bw_off);
    }
}

/* blend_row() on the display display_for() gave, or reach()'s failure. */
static inline __attribute__((always_inline)) void blend_row_at(lumi_vm_call *c, uint32_t context, any32 *display,
                                                               uint32_t colour, uint32_t x, uint32_t y)
{
    if (display != NULL)
        blend_row(display, colour, x, y);
    else if (y <= 1)
        (void)reach(c, context);
}

static inline __attribute__((always_inline)) uint32_t fill_pixel_native_body(lumi_vm_call *c, uint32_t context,
                                                                             uint32_t sp, const uint8_t *args)
{
    uint32_t x = arg(c, sp, args, 1), y;

    if (x > 23 || (y = arg(c, sp, args, 2)) > 1)
        RETURN(fill_pixel_native, 0);
    fill_pixel(c, context, args, arg(c, sp, args, 0), x, y);
    RETURN(fill_pixel_native_2, 0);
}

BOTH_WAYS(fill_pixel_native)

static inline __attribute__((always_inline)) uint32_t blend_pixel_native_body(lumi_vm_call *c, uint32_t context,
                                                                              uint32_t sp, const uint8_t *args)
{
    uint32_t x = arg(c, sp, args, 1), colour, y;

    if (x <= 23) {
        colour = arg(c, sp, args, 0);
        y = arg(c, sp, args, 2);
        blend_row_at(c, context, display_for(c, context, args), colour, x, y);
    }
    RETURN(blend_pixel_native, 0);
}

BOTH_WAYS(blend_pixel_native)

typedef struct {
    int32_t x0, x1, y0, y1;
} area;

/* Stock's clip of a rectangle to the display: its ends are 32-bit sums,
 * compared signed.
 */
static area clip(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    area a;

    a.x0 = lumi_vm_signed(x) < 0 ? 0 : lumi_vm_signed(x);
    a.x1 = lumi_vm_signed(x + w) < 24 ? lumi_vm_signed(x + w) : 24;
    a.y0 = lumi_vm_signed(y) < 0 ? 0 : lumi_vm_signed(y);
    a.y1 = lumi_vm_signed(y + h) < 2 ? lumi_vm_signed(y + h) : 2;
    return a;
}

/* Stock 0x08028182. */
static DIRECT uint32_t fill_rect(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t colour = arg(c, sp, args, 0);
    area a = clip(arg(c, sp, args, 1), arg(c, sp, args, 2), arg(c, sp, args, 3), arg(c, sp, args, 4));
    int32_t x, y;

    for (y = a.y0; y < a.y1; ++y)
        for (x = a.x0; x < a.x1; ++x)
            fill_pixel(c, context, args, colour, (uint32_t)x, (uint32_t)y);
    RETURN(fill_rect, 0);
}

/* Stock 0x08023804, on the display display_for() gave. */
static __attribute__((noinline)) void blend_rect(any32 *display, uint32_t colour, uint32_t x, uint32_t y, uint32_t w,
                                                 uint32_t h)
{
    area a = clip(x, y, w, h);
    int32_t i, j;

    for (j = a.y0; j < a.y1; ++j) {
        PACE(br_row);
        for (i = a.x0; i < a.x1; ++i) {
            PACE(br_pixel);
            blend_pixel(display, colour, (uint32_t)i, (uint32_t)j);
        }
    }
    PACE(br_end);
}

/* blend_rect() on the display display_for() gave, or reach()'s failure where
 * the rectangle has a pixel.
 */
static inline __attribute__((always_inline)) void blend_rect_at(lumi_vm_call *c, uint32_t context, any32 *display,
                                                                uint32_t colour, uint32_t x, uint32_t y, uint32_t w,
                                                                uint32_t h)
{
    area a;

    if (display != NULL) {
        blend_rect(display, colour, x, y, w, h);
        return;
    }
    a = clip(x, y, w, h);
    if (a.x0 < a.x1 && a.y0 < a.y1)
        (void)reach(c, context);
}

static DIRECT uint32_t blend_rect_native(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t colour = arg(c, sp, args, 0), x = arg(c, sp, args, 1), y = arg(c, sp, args, 2), w = arg(c, sp, args, 3);
    uint32_t h = arg(c, sp, args, 4);

    blend_rect_at(c, context, display_for(c, context, args), colour, x, y, w, h);
    RETURN(blend_rect_native, 0);
}

/* Stock 0x08028C1A: corners c0 top left, c1 top right, c2 bottom right, c3
 * bottom left.
 */
static DIRECT uint32_t blend_gradient_rect(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t c0 = arg(c, sp, args, 0), c1 = arg(c, sp, args, 1), c2 = arg(c, sp, args, 2), c3 = arg(c, sp, args, 3);
    uint32_t x = arg(c, sp, args, 4), y = arg(c, sp, args, 5), w = arg(c, sp, args, 6), h = arg(c, sp, args, 7), fx, fy;
    area a = clip(x, y, w, h);
    any32 *screen = display_for(c, context, args);
    int32_t i, j;

    for (j = a.y0; j < a.y1; ++j) {
        fy = (uint8_t)lumi_vm_sdiv(255 * ((uint32_t)j - y), h - 1);
        for (i = a.x0; i < a.x1; ++i) {
            fx = (uint8_t)lumi_vm_sdiv(255 * ((uint32_t)i - x), w - 1);
            blend_at(c, context, screen,
                     lumi_argb_lerp(lumi_argb_lerp(c0, c1, fx), lumi_argb_lerp(c3, c2, fx), fy), (uint32_t)i,
                     (uint32_t)j);
        }
    }
    RETURN(blend_gradient_rect, 0);
}

typedef struct {
    uint32_t colour, fill, context;
    float x, y, radius;
    any32 *display; /* display_for()'s */
} circle;

/* Stock 0x08023708 as blendCircle calls it: its last two arguments 0 and 1.0.
 * Outside the edge band stock tests the far side, then the near one.
 */
static __attribute__((noinline)) void circle_pixel(lumi_vm_call *c, const circle *s, int32_t x, int32_t y)
{
    float dx = lumi_vfp_sub((float)(uint32_t)x, s->x), dy = lumi_vfp_sub((float)(uint32_t)y, s->y);
    float d = lumi_vfp_sqrt(lumi_fma(dy, dy, lumi_vfp_mul(dx, dx))), r = lumi_vfp_sub(d, s->radius), e = lumi_abs(r);
    uint32_t alpha;

    if (s->fill != 0 && s->radius >= d) {
        PACE(cp_fill);
        blend_at(c, s->context, s->display, s->colour, (uint32_t)x, (uint32_t)y);
    } else if (e < 1.0f) {
        alpha = s->colour >> 24;
        alpha = (alpha - (uint8_t)lumi_vcvt_u32(lumi_vfp_mul((float)alpha, e))) & 0xFF;
        PACE(cp_edge);
        blend_at(c, s->context, s->display, (s->colour & 0xFFFFFFu) | alpha << 24, (uint32_t)x, (uint32_t)y);
    } else if (!(r > -1.0f)) {
        PACE(cp_inside);
    } else {
        PACE(cp_outside);
    }
}

/* min(value, limit), then 0 for a negative one: stock's two selects, without
 * a branch.
 */
static int32_t span(uint32_t value, int32_t limit)
{
    uint32_t v = lumi_vm_signed(value) >= limit ? (uint32_t)limit : value;

    return lumi_vm_signed(v & ~lumi_vm_asr(v, 31));
}

/* Stock 0x0802384C with its edge width 1.0 and its second flag 0: from a
 * radius of 2 the bands round the edge pixel by pixel, the inside as one
 * rectangle.
 */
static DIRECT uint32_t blend_circle(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    float right, left, bottom, top;
    int32_t it, ib, il, ir, x0, x1, y0, y1, t, yb, yt, xl, xr, x, y;
    circle s;

    s.colour = arg(c, sp, args, 0);
    s.x = argf(c, sp, args, 1);
    s.y = argf(c, sp, args, 2);
    s.radius = argf(c, sp, args, 3);
    s.fill = arg(c, sp, args, 4) != 0;
    s.context = context;
    s.display = display_for(c, context, args);
    right = lumi_vfp_add(s.x, s.radius);
    if (right < 0.0f)
        RETURN(blend_circle, 0);
    left = lumi_vfp_sub(s.x, s.radius);
    if (left > 24.0f)
        RETURN(circle_left, 0);
    bottom = lumi_vfp_add(s.radius, s.y);
    if (bottom < 0.0f)
        RETURN(circle_below, 0);
    top = lumi_vfp_sub(s.y, s.radius);
    if (top > 2.0f)
        RETURN(circle_above, 0);
    it = lumi_vfp_i32(top);
    ib = lumi_vfp_i32(bottom);
    il = lumi_vfp_i32(left);
    ir = lumi_vfp_i32(right);
    y0 = span((uint32_t)it - 1, 2);
    y1 = span((uint32_t)ib + 2, 2);
    x0 = span((uint32_t)il - 1, 24);
    x1 = span((uint32_t)ir + 2, 24);
    /* Each band's loops have the shape of stock's: some test the columns
     * first, and some repeat until the end.
     */
    if (s.radius < 2.0f) {
        for (y = y0; y < y1; ++y) {
            PACE(band0_row);
            for (x = x0; x < x1; ++x) {
                PACE(band0_pixel);
                circle_pixel(c, &s, x, y);
            }
        }
        RETURN(blend_circle_2, 0);
    }
    /* The edge width less one, VCVT(1.0 - 1.0), adds 0 to each band. */
    t = lumi_vfp_i32(lumi_vfp_add(
        lumi_vfp_sub(s.radius, lumi_vfp_sqrt(lumi_vfp_mul(lumi_vfp_mul(s.radius, s.radius), 0.5f))), 0.5f));
    yb = span((uint32_t)ib - (uint32_t)t, 2);
    if (yb < y1) {
        y = yb;
        PACE(band1);
        do {
            PACE(band1_row);
            for (x = x0; x < x1; ++x) {
                PACE(band1_pixel);
                circle_pixel(c, &s, x, y);
            }
        } while (++y != y1);
    }
    yt = span((uint32_t)it + (uint32_t)t + 2, 2);
    if (yt > y0) {
        y = y0;
        PACE(band2);
        do {
            PACE(band2_row);
            for (x = x0; x < x1; ++x) {
                PACE(band2_pixel);
                circle_pixel(c, &s, x, y);
            }
        } while (++y != yt);
    }
    xl = span((uint32_t)il + (uint32_t)t + 2, 24);
    if (xl > x0) {
        PACE(band3);
        for (y = yt; y < yb; ++y) {
            x = x0;
            PACE(band3_row);
            do {
                PACE(band3_pixel);
                circle_pixel(c, &s, x, y);
            } while (++x != xl);
        }
    }
    xr = span((uint32_t)ir - (uint32_t)t, 24);
    if (xr < x1) {
        PACE(band4);
        for (y = yt; y < yb; ++y) {
            x = xr;
            PACE(band4_row);
            do {
                PACE(band4_pixel);
                circle_pixel(c, &s, x, y);
            } while (++x != x1);
        }
    }
    if (s.fill == 0)
        RETURN(circle_hollow, 0);
    blend_rect_at(c, context, s.display, s.colour, (uint32_t)xl, (uint32_t)yt, (uint32_t)(xr - xl),
                  (uint32_t)(yb - yt));
    RETURN(blend_circle_3, 0);
}

static DIRECT uint32_t add_pressure_point(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    unsigned int i;

    (void)context;
    for (i = 1; i <= 3; ++i)
        (void)arg(c, sp, args, i);
    RETURN(add_pressure_point, 0);
}

/* Stock 0x080286F6: each nonzero value decays and is blended onto its pixel,
 * for as many entries as the count says.
 */
static DIRECT uint32_t draw_pressure_map(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t count, inside, i, at, value, left, colour, old, alpha;
    uint8_t *map;
    any32 *pixel;

    (void)sp;
    (void)args;
    if (!reach_first(c, context, args))
        return 0;
    map = image(c, VM_PRESSURE);
    count = *(any16 *)map;
    inside = count < LUMI_VM_PIXELS ? count : LUMI_VM_PIXELS;
    for (i = 0; i != inside; ++i) {
        value = (uint32_t)(int32_t)*(anys16 *)(map + 2 + 2 * i);
        if (value == 0) {
            PACE(pressure_zero);
            continue;
        }
        left = value - (uint32_t)(int32_t)*(anys16 *)(map + 0x62 + 2 * i);
        colour = *(any32 *)(map + 0xC4 + 4 * i);
        alpha = lumi_vm_asr(value, 1);
        if (lumi_vm_signed(alpha) >= 255)
            alpha = 255;
        *(any16 *)(map + 2 + 2 * i) = (uint16_t)(left & ~lumi_vm_asr(left, 31));
        pixel = (any32 *)image(c, VM_DISPLAY + 4 * i);
        *pixel = vm_blend(*pixel, (colour & 0xFFFFFFu) | alpha << 24);
        PACE(pressure_blend);
    }
    for (; i < count && ok(c); ++i) { /* past the map's entries */
        at = VM_PRESSURE + 2 + 2 * i;
        value = (uint32_t)lumi_vm_s16(get16(c, at));
        if (value == 0)
            continue;
        left = value - (uint32_t)lumi_vm_s16(get16(c, at + 0x60));
        colour = get32(c, VM_PRESSURE + 0xC4 + 4 * i);
        old = get32(c, VM_DISPLAY + 4 * i);
        alpha = lumi_vm_asr(value, 1);
        if (lumi_vm_signed(alpha) >= 255)
            alpha = 255;
        set16(c, at, lumi_vm_signed(left) < 0 ? 0 : left);
        set32(c, VM_DISPLAY + 4 * i, vm_blend(old, (colour & 0xFFFFFFu) | alpha << 24));
    }
    RETURN(draw_pressure_map, 0);
}

/* Stock's digit glyphs and its '-' (0x08033298, 0x080331D8): bit row + column
 * * height of bits. drawNumber shows no other character.
 */
typedef struct {
    uint32_t bits, width, height;
} glyph;

static const glyph digit_glyphs[10] = {{32319, 3, 5}, {993, 2, 5},   {24253, 3, 5}, {32433, 3, 5},
                                       {31879, 3, 5}, {30391, 3, 5}, {30399, 3, 5}, {7969, 3, 5},
                                       {32447, 3, 5}, {32439, 3, 5}};
static const glyph minus_glyph = {132, 2, 5};

/* Stock 0x08028AFC's text from at on: 5 columns a character, each row of a
 * glyph column by column. A column without a pixel takes stock's steps, so it
 * has no pad. With probe it draws nothing and gives whether it would draw a
 * pixel; only the drawing has pads.
 */
static inline __attribute__((always_inline)) int draw_text(any32 *display, uint32_t colour, uint32_t x, uint32_t y,
                                                           const char *at, int probe)
{
    const glyph *g;
    int32_t row, column;
    uint32_t bits, width, height, shift;

    for (; *at != '\0'; ++at, x += 5) {
        if ((uint8_t)(*at - '0') <= 9) {
            g = &digit_glyphs[*at - '0'];
            if (!probe) {
                PACE(dn_digit);
            }
        } else {
            g = &minus_glyph;
            if (!probe) {
                PACE(dn_minus);
            }
        }
        bits = g->bits;
        width = g->width;
        height = g->height;
        for (row = 0; row < (int32_t)height; ++row)
            for (column = 0, shift = (uint32_t)row; column < (int32_t)width; ++column, shift += height)
                if ((bits >> shift & 1) != 0 && x + (uint32_t)column <= 23) {
                    if (!probe) {
                        PACE(dn_pixel);
                        blend_row(display, colour, x + (uint32_t)column, y + (uint32_t)row);
                    } else if (y + (uint32_t)row <= 1) {
                        return 1;
                    }
                }
    }
    return 0;
}

/* Stock 0x08028AFC: the digits from the last up, then any '-'. */
static DIRECT uint32_t draw_number(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t n = arg(c, sp, args, 0), colour = arg(c, sp, args, 1), x = arg(c, sp, args, 2), y = arg(c, sp, args, 3);
    uint32_t sign = lumi_vm_asr(n, 31), v = (n ^ sign) - sign;
    char text[12], *at = &text[11];
    any32 *screen = display_for(c, context, args);

    *at = '\0';
    do {
        PACE(dn_convert);
        *--at = (char)('0' + v % 10);
        v /= 10;
    } while (v != 0);
    if (sign != 0)
        *--at = '-';
    if (screen != NULL)
        (void)draw_text(screen, colour, x, y, at, 0);
    else if (draw_text(NULL, colour, x, y, at, 1))
        (void)reach(c, context);
    RETURN(draw_number, 0);
}

static void clear_display(lumi_vm_call *c, uint32_t context, const uint8_t *args, uint32_t colour)
{
    uint8_t *p, *end;

    if (!reach_first(c, context, args))
        return;
    p = image(c, VM_DISPLAY);
    end = p + 4 * LUMI_VM_PIXELS;
    do {
        *(any32 *)p = colour;
        p += 4;
    } while (p != end);
}

static DIRECT uint32_t clear_black(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)sp;
    (void)args;
    clear_display(c, context, args, 0xFF000000u);
    RETURN(clear_black, 0);
}

static DIRECT uint32_t clear_colour(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    clear_display(c, context, args, arg(c, sp, args, 0));
    RETURN(clear_colour, 0);
}

/* sendMIDI: the bytes to stock's raw sender 0x0802AB38 from a 4-byte buffer on
 * its stack, which holds leftovers past n. Where the sender would read them,
 * the call stops before anything changes. Fixed (F27): a channel message shorter
 * than its status needs is not sent, unless an open SysEx takes its bytes (none does: O3).
 */
static DIRECT uint32_t send_midi(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args, unsigned int n)
{
    lumi_midi_out *out = c->env->out;
    const lumi_midi_out_config *config;
    uint8_t message[3] = {0, 0, 0};
    unsigned int i, type;

    for (i = 0; i < n; ++i)
        message[i] = (uint8_t)arg(c, sp, args, i);
    if (!reach_first(c, context, args))
        return 0;
    config = lumi_vm_route(c);
    type = message[0] & 0xF0u;
    if (LUMI_FIX_F27 && (LUMI_FIX_O3 || out->sysex_length == 0) && type >= 0x80 && type <= 0xE0 &&
        n < (type == 0xC0 || type == 0xD0 ? 2u : 3u))
        return 0;
    if (!LUMI_FIX_F27 && n < 3 &&
        !(out->sysex_length == 0 ? message[0] == 0xF0 : out->sysex_length < LUMI_MIDI_OUT_SYSEX_SIZE) &&
        ((type == 0xB0 && (n == 1 || message[1] == lumi_midi_out_value(config, LUMI_MIDI_OUT_SLIDE_CC))) ||
         (n == 2 && out->filter != 0 &&
          (type == 0xA0 || type == 0xE0 ||
           (type == 0xB0 && message[1] == (uint8_t)lumi_midi_out_value(config, LUMI_MIDI_OUT_SLIDE_CC))))))
        return unsupported(c);
    lumi_vm_result(c, lumi_midi_out_raw(out, config, message, n));
    return 0;
}

static DIRECT uint32_t send_midi_1(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    RETURN(send_midi_1, send_midi(c, context, sp, args, 1));
}

static DIRECT uint32_t send_midi_2(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    RETURN(send_midi_2, send_midi(c, context, sp, args, 2));
}

static DIRECT uint32_t send_midi_3(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    RETURN(send_midi_3, send_midi(c, context, sp, args, 3));
}

/* Stock 0x0802B0DC and 0x0802B10E: expanded notes use the raw sender;
 * generated control changes go directly to the transport router, bypassing
 * the duplicate filter and its slide-value update. */
void lumi_vm_note(lumi_vm_call *c, uint8_t status, uint8_t channel, uint8_t note, uint8_t velocity)
{
    lumi_chord_config config;
    lumi_chord_output output;
    unsigned int i;

    if (!ok(c) || channel > 15)
        return;
    if (lumi_store_chord_config(&c->env->config->table, &config) != LUMI_KEYS_OK ||
        lumi_chord_note(c->env->chord, &config, status, (uint8_t)channel, (uint8_t)note, (uint8_t)velocity,
                        &output) != LUMI_KEYS_OK)
    {
        /* Fixed (C5): no chord or scale id fails; a call that cannot be made sends nothing. */
        if (!LUMI_FIX_C5)
            (void)unsupported(c);
        return;
    }
    for (i = 0; i < output.count && ok(c); ++i) {
        if ((output.midi[i][0] & 0xF0u) == 0xB0u)
            lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), output.midi[i], 3));
        else
            lumi_vm_result(c, lumi_midi_out_send(c->env->out, lumi_vm_route(c), output.midi[i][0], output.midi[i][1],
                                                 output.midi[i][2]));
    }
}

static DIRECT uint32_t send_note(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args, uint8_t status)
{
    uint32_t channel = arg(c, sp, args, 0) & 0xFF, note = arg(c, sp, args, 1) & 0x7F, velocity = arg(c, sp, args, 2) & 0x7F;

    if (reach_first(c, context, args))
        lumi_vm_note(c, status, (uint8_t)channel, (uint8_t)note, (uint8_t)velocity);
    return 0;
}

static DIRECT uint32_t note_on(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    RETURN(note_on, send_note(c, context, sp, args, 0x90));
}

static DIRECT uint32_t note_off(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    RETURN(note_off, send_note(c, context, sp, args, 0x80));
}

static DIRECT uint32_t aftertouch(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t channel = arg(c, sp, args, 0), note = arg(c, sp, args, 1), value = arg(c, sp, args, 2);

    if (reach_first(c, context, args))
        lumi_vm_result(c, lumi_midi_out_poly_pressure(c->env->out, lumi_vm_route(c), (uint8_t)channel,
                                                      (uint8_t)note, (uint8_t)value));
    RETURN(aftertouch, 0);
}

static DIRECT uint32_t control_change(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t channel = arg(c, sp, args, 0), control = arg(c, sp, args, 1), value = arg(c, sp, args, 2);

    if (reach_first(c, context, args))
        lumi_vm_result(c, lumi_midi_out_control(c->env->out, lumi_vm_route(c), (uint8_t)channel,
                                                (uint8_t)control, (uint8_t)value));
    RETURN(control_change, 0);
}

/* The channel's bend record where it lives, for the channels there are: a read or write of
 * it is the same through the map, which takes many times as long. NULL for a channel
 * beyond the sixteen, or a failed call, which take the map. */
static inline __attribute__((always_inline)) lumi_midi_out_bend *bend_record(lumi_vm_call *c, uint32_t channel)
{
    return channel < 16 && c->status == LUMI_KEYS_OK ? &c->env->out->bend[channel] : NULL;
}

/* Stock 0x0802AD8C through the channel's bend record, the channel not bounded. */
static DIRECT uint32_t pitch_bend(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t channel = arg(c, sp, args, 0) & 0xFF, value = arg(c, sp, args, 1) & 0xFFFF, record = VM_BENDS + 8 * channel;
    lumi_midi_out_bend *bend;

    if (!reach_first(c, context, args))
        return 0;
    if (LUMI_FIX_F26 && channel > 15) /* fixed: no record past channel 15's */
        RETURN(pitch_bend, 0);
    bend = bend_record(c, channel);
    if (bend != NULL) {
        if (bend->counter > 31) {
            bend->target = (uint16_t)value;
            RETURN(pitch_bend, 0);
        }
        bend->current = (uint16_t)value;
    } else {
        if (lumi_vm_signed(get32(c, record)) > 31) {
            set16(c, record + 6, value);
            RETURN(pitch_bend, 0);
        }
        set16(c, record + 4, value);
    }
    if (ok(c))
        lumi_vm_result(c, lumi_midi_out_send(c->env->out, lumi_vm_route(c), (uint8_t)(0xE0 | (channel & 0x0F)),
                                             (uint8_t)(value & 0x7F), (uint8_t)(value >> 7 & 0x7F)));
    RETURN(pitch_bend_2, 0);
}

/* Stock 0x08028070: a glide to value over steps clamped to 32..6000 as
 * unsigned, the channel not bounded.
 */
static DIRECT uint32_t pitch_bend_glide(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t channel = arg(c, sp, args, 0) & 0xFF, value = arg(c, sp, args, 1), steps = arg(c, sp, args, 2);
    uint32_t record = VM_BENDS + 8 * channel, clamped;
    lumi_midi_out_bend *bend;

    if (!reach_first(c, context, args))
        return 0;
    if (LUMI_FIX_F26 && channel > 15) /* fixed: no record past channel 15's */
        RETURN(pitch_bend_glide, 0);
    clamped = steps >= 6000 ? 6000 : steps < 32 ? 32 : steps;
    /* Fixed (F30): the flush takes 32 off every 16 ms, so the time counts double. */
    if (LUMI_FIX_F30)
        clamped *= 2;
    bend = bend_record(c, channel);
    if (bend != NULL) {
        bend->counter = (int32_t)clamped;
        bend->target = (uint16_t)value;
    } else {
        set32(c, record, clamped);
        set16(c, record + 6, value & 0xFFFF);
    }
    RETURN(pitch_bend_glide, 0);
}

/* Stock 0x0802ADD2: two bytes to the raw sender. */
static DIRECT uint32_t channel_pressure(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t value = arg(c, sp, args, 1), channel = arg(c, sp, args, 0);

    if (reach_first(c, context, args))
        lumi_vm_result(c, lumi_midi_out_send_two(c->env->out, lumi_vm_route(c), 0xD0 | (channel & 0x0F),
                                                 (uint8_t)(value & 0x7F)));
    RETURN(channel_pressure, 0);
}

static DIRECT uint32_t add_pitch_correction_pad(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    unsigned int i;

    (void)context;
    for (i = 2; i <= 5; ++i)
        (void)arg(c, sp, args, i);
    RETURN(add_pitch_correction_pad, 0);
}

/* Stock 0x08028D0A: the allocator's mode, zone and range, and the table's
 * channel entries without the setter's follow-ups. Outside MPE the zone byte
 * keeps its value.
 */
static DIRECT uint32_t set_channel_range(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    lumi_config_table *table = &c->env->config->table;
    lumi_keys_channels *channels = &c->env->keys->channels;
    uint32_t mpe = arg(c, sp, args, 0) != 0, lo = arg(c, sp, args, 1) & 0xFF, hi = arg(c, sp, args, 2) & 0xFF, t;

    if (lo > 15)
        RETURN(set_channel_range_low, 0);
    if (hi > 15)
        RETURN(set_channel_range_high, 0);
    if (!reach_first(c, context, args))
        RETURN(set_channel_range_context, 0);
    uint32_t swapped = lo > hi;

    if (swapped) {
        t = lo;
        lo = hi;
        hi = t;
    }
    if (mpe && hi == 14) {
        channels->mode = 1;
        channels->hi = 14;
        channels->zone = 1;
        channels->lo = (uint8_t)lo;
        lumi_config_table_set(table, 9, (int32_t)(15 - lo));
        if (swapped)
            RETURN(set_channel_range_upper_swapped, 0);
        RETURN(set_channel_range_upper, 0);
    } else if (mpe) {
        channels->mode = 1;
        channels->zone = 0;
        channels->lo = 1;
        channels->hi = (uint8_t)hi;
        lumi_config_table_set(table, 9, (int32_t)hi);
        if (swapped)
            RETURN(set_channel_range_lower_swapped, 0);
        RETURN(set_channel_range_lower, 0);
    } else if (lo == hi) {
        channels->mode = 2;
        channels->hi = (uint8_t)lo;
        channels->lo = (uint8_t)lo;
        lumi_config_table_set(table, 0, (int32_t)lo + 1);
        if (swapped)
            RETURN(set_channel_range_single_swapped, 0);
        RETURN(set_channel_range_single, 0);
    } else {
        channels->mode = 0;
        channels->hi = (uint8_t)hi;
        channels->lo = (uint8_t)lo;
        lumi_config_table_set(table, 0, (int32_t)lo + 1);
        lumi_config_table_set(table, 1, (int32_t)channels->hi + 1);
        if (swapped)
            RETURN(set_channel_range_multi_swapped, 0);
        RETURN(set_channel_range_multi, 0);
    }
}

/* Stock 0x0802A026: lumi_keys' allocator, with the range set from the table at
 * each call for modes 0 and 2 and zones 0 and 1 of mode 1, left as it is
 * otherwise. Scores live in a 16-byte buffer on stock's stack: a range
 * reaching past channel 15 overwrites its saved registers. The channel is not
 * bounded where the range gives it; the result is its low 4 bits.
 *
 * With no channel vacant stock scores all 16 channels, those outside the
 * range in the buffer's earlier bytes: its own saved r0 to r3 at the call
 * from the fast loop (the allocator, the note, the native at 0x0802A189 and
 * the object + 0x1000). Which of those bytes are zero sets its cycles: bit k
 * of STACK_BYTES is byte k's, byte 4 the note's.
 */
#define STACK_BYTES 0xBF0Bu

static DIRECT uint32_t assign_channel(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    lumi_config_table *table = &c->env->config->table;
    lumi_keys_channels *channels = &c->env->keys->channels;
    uint32_t note = arg8(c, sp, args, 0), mode, zone, lo, hi, k, count, ch, stack, range;
    uint32_t vacant = 0, same = 0xFF, after = 0xFF, first = 0xFF, best;
    int32_t distance;
    uint8_t score[16];

    if (!ok_first(c, args))
        return 0;
    mode = (uint8_t)lumi_config_table_value(table, 2);
    if (!reach(c, context))
        return 0;
    channels->mode = (uint8_t)mode;
    zone = (uint8_t)lumi_config_table_value(table, 40);
    channels->zone = (uint8_t)zone;
    if (mode == 1) {
        if (zone == 0) {
            channels->lo = 1;
            channels->hi = (uint8_t)lumi_config_table_value(table, 9);
            PACE(assign_lower);
        } else if (zone == 1) {
            channels->hi = 14;
            channels->lo = (uint8_t)(15 - (uint32_t)lumi_config_table_value(table, 9));
            PACE(assign_upper);
        } else {
            PACE(assign_zone);
        }
    } else if (mode == 0) {
        channels->lo = (uint8_t)((uint32_t)lumi_config_table_value(table, 0) - 1);
        channels->hi = (uint8_t)((uint32_t)lumi_config_table_value(table, 1) - 1);
        PACE(assign_multi);
    } else if (mode == 2) {
        ch = (uint8_t)((uint32_t)lumi_config_table_value(table, 0) - 1);
        channels->lo = (uint8_t)ch;
        channels->hi = (uint8_t)ch;
        PACE(assign_single);
        goto found;
    } else {
        PACE(assign_mode);
    }
    lo = channels->lo;
    hi = channels->hi;
    /* Fixed (F28): the range's channels up to 15, the 16 the scores have room for. */
    if (LUMI_FIX_F28 && hi > 15)
        hi = 15;
    for (k = lo; k <= hi; ++k) {
        if (k > 15)
            return unsupported(c);
        count = channels->count[k];
        if (count == 0) {
            if (channels->released[k] == note)
                same = k;
            ++vacant;
            if (first == 0xFF)
                first = k;
            if (channels->last < k) {
                if (after > 15)
                    after = k;
                PACE(assign_later);
            } else {
                PACE(assign_earlier);
            }
        } else {
            PACE(assign_busy);
        }
        score[k] = (uint8_t)count;
    }
    if (vacant != 0) {
        if (same <= 15) {
            ch = same;
            PACE(assign_same);
        } else if (after <= 15) {
            ch = after;
            PACE(assign_after);
        } else {
            ch = first; /* the first vacant channel: at most 15 */
            PACE(assign_first);
        }
    } else {
        stack = STACK_BYTES | (uint32_t)(note != 0) << 4;
        range = lo <= hi ? (0xFFFFu << lo & 0xFFFFu >> (15 - hi)) : 0; /* hi is at most 15 */
        for (k = 0; k < 16; ++k) {
            distance = lumi_vm_s8(note - channels->released[k]);
            if (distance < 0)
                distance = lumi_vm_s8(channels->released[k] - note);
            if ((range >> k & 1) == 0) {
                /* stock's own saved registers: no score */
                if (distance == 0)
                    PACE(score_stack_same);
                else if (distance > 4)
                    PACE(score_stack_far);
                else if ((stack >> k & 1) != 0)
                    PACE(score_stack_near);
                else
                    PACE(score_stack_zero);
            } else if (distance == 0) {
                score[k] = (uint8_t)(score[k] + 5);
                PACE(score_same);
            } else if (distance > 4) {
                PACE(score_far);
            } else {
                --score[k]; /* every count in the range is not 0 */
                PACE(score_near);
            }
        }
        best = 0xFF;
        ch = lo;
        for (k = lo; k <= hi; ++k) {
            if (score[k] < best) {
                ch = k;
                best = score[k];
                PACE(score_less);
            } else {
                PACE(score_more);
            }
        }
    }
found:
    /* Fixed (F28): a channel past 15, of a range that holds none, is not recorded. */
    if (!LUMI_FIX_F28 || ch <= 15)
        channels->last = (uint8_t)ch;
    if (ch <= 15) {
        ++channels->count[ch];
        PACE(assign);
    } else if (!LUMI_FIX_F28) {
        set8(c, VM_ALLOCATOR + 7 + ch, get8(c, VM_ALLOCATOR + 7 + ch) + 1); /* past the counts */
    }
    RETURN(assign_channel, ch & 0x0F);
}

/* Stock 0x08028150: forgets the channel's bend, pressure and slide, and every
 * poly pressure; the channel is not bounded.
 */
static void reset_filter(lumi_vm_call *c, uint32_t channel)
{
    lumi_midi_out *out = c->env->out;
    uint8_t *p, *end;
    uint32_t i;

    if (channel <= 15) {
        out->last_bend[channel] = 0xFFFF;
        out->last_pressure[channel] = 0xFF;
        out->last_slide[channel] = 0xFF;
        for (p = out->poly[0], end = p + sizeof out->poly; p != end; p += 3) {
            p[0] = 0xFF;
            p[1] = 0xFF;
            p[2] = 0xFF;
            PACE(reset_poly);
        }
        return;
    }
    /* Fixed (F6): no fields past channel 15's; every poly pressure is still forgotten. */
    if (!LUMI_FIX_F6) {
        set16(c, VM_FILTER + 2 + 2 * channel, 0xFFFF); /* past the channels' fields */
        set8(c, VM_FILTER + 0x22 + channel, 0xFF);
        set8(c, VM_FILTER + 0x52 + channel, 0xFF);
    }
    for (i = 0x62; i < 0xAA; ++i)
        set8(c, VM_FILTER + i, 0xFF);
}

/* Stock 0x0802A198, then the filter reset. */
static inline __attribute__((always_inline)) uint32_t deassign_channel_body(lumi_vm_call *c, uint32_t context,
                                                                            uint32_t sp, const uint8_t *args)
{
    lumi_keys_channels *channels = &c->env->keys->channels;
    uint32_t channel = arg8(c, sp, args, 1), note = arg8(c, sp, args, 0), count;

    if (!reach_first(c, context, args))
        return 0;
    if (channel <= 15) {
        count = channels->count[channel];
        channels->released[channel] = (uint8_t)note;
        if (count != 0) {
            channels->count[channel] = (uint8_t)(count - 1);
            PACE(deassign_count);
        } else {
            PACE(deassign_none);
        }
    } else {
        PACE(deassign_past);
    }
    reset_filter(c, arg8(c, sp, args, 1));
    RETURN(deassign_channel, 0);
}

BOTH_WAYS(deassign_channel)

/* Stock 0x080288B0. */
static DIRECT uint32_t control_channel(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    lumi_config_table *table = &c->env->config->table;
    lumi_keys_channels *channels = &c->env->keys->channels;
    uint32_t channel = (uint32_t)lumi_config_table_value(table, 0) - 1, mode, zone;

    (void)sp;
    (void)args;
    if (!reach_first(c, context, args))
        return 0;
    channels->lo = (uint8_t)channel;
    mode = (uint8_t)lumi_config_table_value(table, 2);
    channels->mode = (uint8_t)mode;
    zone = (uint8_t)lumi_config_table_value(table, 40);
    channels->zone = (uint8_t)zone;
    if (mode == 1) {
        if (zone == 0)
            RETURN(control_channel, 0);
        if (zone == 1)
            RETURN(control_channel_2, 15);
    }
    RETURN(control_channel_3, channels->lo);
}

static DIRECT uint32_t duplicate_filter(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t on = arg(c, sp, args, 0) != 0;

    if (reach_first(c, context, args))
        c->env->out->filter = (uint8_t)on;
    RETURN(duplicate_filter, 0);
}

/* The mean of the key's last decoded pair, as an integer through a float. */
static DIRECT uint32_t sensor_value(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t key = arg(c, sp, args, 0) & 0xFF;
    const lumi_sensor_pair *pair;
    float mean;

    (void)context;
    if (!ok_first(c, args))
        return 0;
    if (key >= LUMI_SENSOR_KEYS) /* past stock's 24 values; fixed (F6), 0 */
        return LUMI_FIX_F6 ? 0 : unsupported(c);
    pair = &c->env->sides[key];
    mean = lumi_vfp_mul(lumi_vfp_add(pair->side[0], pair->side[1]), 0.5f);
    RETURN(sensor_value, (uint32_t)lumi_vfp_i32((float)lumi_vfp_i32(mean)));
}

static DIRECT uint32_t power_saving(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    (void)context;
    lumi_vm_power(c, arg(c, sp, args, 0) != 0);
    RETURN(power_saving, 0);
}

static DIRECT uint32_t local_config(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t id = arg(c, sp, args, 0) & 0xFF;

    (void)context;
    RETURN(local_config, ok_first(c, args) ? (uint32_t)lumi_config_table_value(&c->env->config->table, id) : 0);
}

/* Stock 0x0802BD1C (lumi_config_set). */
static DIRECT uint32_t set_local_config(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    lumi_config *config = c->env->config;
    uint32_t id = arg(c, sp, args, 0) & 0xFF;
    int32_t value = lumi_vm_signed(arg(c, sp, args, 1));
    lumi_config_env env;

    if (!ok_first(c, args) || lumi_config_table_value(&config->table, id) == value || !reach_first(c, context, args))
        RETURN(set_local_config, 0);
    env.out = c->env->out;
    env.route = lumi_vm_route(c);
    env.host = c->vm->api;
    env.device = c->env->in->device;
    env.tick = c->env->tick;
    env.topology = NULL;
    lumi_config_apply(config, &env, c->env->topology, id, value);
    if (id == 2)
        RETURN(set_local_config_mode, 0);
    RETURN(set_local_config_2, 0);
}

/* Stock 0x0802BA40 (request) and 0x0802B9B0 (set): a packet of type 0x10 to
 * the block through the config sender, which is the router.
 */
static void remote_config(lumi_vm_call *c, uint32_t block, int request, uint32_t id, uint32_t value)
{
    lumi_packet packet;

    lumi_packet_begin(&packet, device_of(c, block));
    if (lumi_packet_room(&packet, 0x33)) {
        lumi_packet_bits(&packet, 0x10, 7);
        if (request) {
            lumi_packet_bits(&packet, 1, 4);
            lumi_packet_bits(&packet, records(c) != 0 ? own(c, LUMI_TOPOLOGY_UID, 4) : 0, 32);
            lumi_packet_bits(&packet, id, 8);
        } else {
            lumi_packet_bits(&packet, 0, 4);
            lumi_packet_bits(&packet, id, 8);
            lumi_packet_bits(&packet, value, 32);
        }
    }
    lumi_packet_finish(&packet);
    if (ok(c))
        lumi_vm_result(c, lumi_midi_out_route(c->env->out, lumi_vm_route(c), packet.data,
                                              lumi_packet_length(&packet)));
}

static DIRECT uint32_t request_remote_config(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t block = arg(c, sp, args, 0), id = arg(c, sp, args, 1) & 0xFF;

    if (reach_first(c, context, args))
        remote_config(c, block, 1, id, 0);
    RETURN(request_remote_config, 0);
}

static DIRECT uint32_t set_remote_config(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t block = arg(c, sp, args, 0), id = arg(c, sp, args, 1) & 0xFF, value = arg(c, sp, args, 2);

    if (reach_first(c, context, args))
        remote_config(c, block, 0, id, value);
    RETURN(set_remote_config, 0);
}

/* Stock 0x08028E58 (lumi_config_set_range), reaching the API byte and the
 * sync through the context only after the range is set.
 */
static DIRECT uint32_t set_local_config_range(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    lumi_config_table *table = &c->env->config->table;
    uint32_t id = arg(c, sp, args, 0) & 0xFF;
    int32_t lo = lumi_vm_signed(arg(c, sp, args, 1)), hi = lumi_vm_signed(arg(c, sp, args, 2)), index, min;

    if (!ok_first(c, args))
        return 0;
    if (lumi_config_table_find(table, id, &index)) {
        PACE(range_found);
        min = table->entries[index].min;
    } else {
        PACE(range_absent);
        min = 0;
    }
    if (lo == min) {
        if (lumi_config_table_max(table, id) == hi)
            RETURN(set_local_config_range, 0);
        PACE(range_max);
    } else {
        PACE(range_min);
    }
    lumi_config_table_range(table, id, lo, hi);
    if (!reach_first(c, context, args) || c->vm->api == 0)
        RETURN(range_quiet, 0);
    if (!lumi_config_table_active(table, id))
        RETURN(range_inactive, 0);
    if (c->env->config->sync != 0)
        RETURN(range_syncing, 0);
    c->env->config->sync_index = 0;
    c->env->config->sync = 1;
    c->env->config->sync_due = c->env->tick + 100;
    RETURN(set_local_config_range_2, 0);
}

static DIRECT uint32_t set_local_config_active(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t id = arg(c, sp, args, 0) & 0xFF, active = arg(c, sp, args, 1) != 0, save = arg(c, sp, args, 2) != 0;

    (void)context;
    if (ok_first(c, args))
        lumi_config_table_flags(&c->env->config->table, id, (uint8_t)active, (uint8_t)save);
    RETURN(set_local_config_active, 0);
}

/* Stock 0x080246DC: the key handler. */
static void key_handler(lumi_vm_call *c, uint32_t own_handler)
{
    c->env->keys->config.key_handler =
        (uint8_t)(own_handler ? LUMI_KEYS_HANDLER_APP_DEFAULT : LUMI_KEYS_HANDLER_LITTLEFOOT);
}

static DIRECT uint32_t default_key_handler(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t on = lumi_vm_signed(arg(c, sp, args, 0)) > 0;

    (void)context;
    if (ok_first(c, args)) {
        key_handler(c, on);
        c->vm->scale_leds = (uint8_t)on; /* stock 0x080236E4 */
    }
    RETURN(default_key_handler, 0);
}

static DIRECT uint32_t default_key_handler_2(lumi_vm_call *c, uint32_t context, uint32_t sp, const uint8_t *args)
{
    uint32_t on = lumi_vm_signed(arg(c, sp, args, 0)) > 0, leds = lumi_vm_signed(arg(c, sp, args, 1)) > 0;

    (void)context;
    if (ok_first(c, args)) {
        key_handler(c, on);
        c->vm->scale_leds = (uint8_t)leds;
    }
    RETURN(default_key_handler_2, 0);
}

static inline __attribute__((always_inline)) uint32_t set_led_body(lumi_vm_call *c, uint32_t context,
                                                                   uint32_t sp, const uint8_t *args)
{
    uint32_t x = arg(c, sp, args, 0), y;

    if (x > 23 || (y = arg(c, sp, args, 1)) > 1)
        RETURN(set_led, 0);
    fill_pixel(c, context, args, arg(c, sp, args, 2), x, y);
    RETURN(set_led_2, 0);
}

BOTH_WAYS(set_led)

static inline __attribute__((always_inline)) uint32_t blend_led_body(lumi_vm_call *c, uint32_t context,
                                                                     uint32_t sp, const uint8_t *args)
{
    uint32_t x = arg(c, sp, args, 0), colour, y;

    if (x <= 23) {
        colour = arg(c, sp, args, 2);
        y = arg(c, sp, args, 1);
        blend_row_at(c, context, display_for(c, context, args), colour, x, y);
    }
    RETURN(blend_led, 0);
}

BOTH_WAYS(blend_led)

const lumi_vm_native lumi_vm_natives[LUMI_VM_NATIVES] = {
    {"min/iii", min_i},
    {"min/fff", min_f},
    {"max/iii", max_i},
    {"max/fff", max_f},
    {"clamp/iiii", clamp_i},
    {"clamp/ffff", clamp_f},
    {"abs/ii", abs_i},
    {"abs/ff", abs_f},
    {"map/ffffff", map_5},
    {"map/ffff", map_3},
    {"mod/iii", mod_i},
    {"getRandomFloat/f", random_float},
    {"getRandomInt/ii", random_int},
    {"log/vi", log_int},
    {"logHex/vi", log_hex},
    {"getFirmwareVersion/i", firmware_version},
    {"getMillisecondCounter/i", milliseconds},
    {"getTimeInCurrentFunctionCall/i", time_in_call},
    {"getBatteryLevel/f", battery_level},
    {"isBatteryCharging/b", battery_charging},
    {"isMasterBlock/b", master_block},
    {"isConnectedToHost/b", connected_to_host},
    {"setStatusOverlayActive/vb", nothing},
    {"getNumBlocksInTopology/i", blocks_in_topology},
    {"getBlockIDForIndex/ii", block_for_index},
    {"getBlockIDOnPort/ii", block_on_port},
    {"getPortToMaster/i", port_to_master},
    {"getBlockTypeForID/ii", block_type},
    {"sendMessageToBlock/viiii", message_to_block},
    {"sendMessageToHost/viii", message_to_host},
    {"getHorizontalDistFromMaster/i", horizontal_distance},
    {"getVerticalDistFromMaster/i", vertical_distance},
    {"getAngleFromMaster/i", angle_from_master},
    {"setAutoRotate/vb", set_auto_rotate},
    {"getClusterIndex/i", cluster_index},
    {"getClusterWidth/i", cluster_width},
    {"getClusterHeight/i", cluster_height},
    {"getClusterXpos/i", cluster_x},
    {"getClusterYpos/i", cluster_y},
    {"getNumBlocksInCurrentCluster/i", blocks_in_cluster},
    {"getBlockIdForBlockInCluster/ii", block_in_cluster},
    {"isMasterInCurrentCluster/b", master_in_cluster},
    {"setClusteringActive/vb", set_clustering_active},
    {"makeARGB/iiiii", make_argb},
    {"blendARGB/iii", blend_argb},
    {"fillPixel/viii", fill_pixel_native},
    {"blendPixel/viii", blend_pixel_native},
    {"fillRect/viiiii", fill_rect},
    {"blendRect/viiiii", blend_rect_native},
    {"blendGradientRect/viiiiiiii", blend_gradient_rect},
    {"blendCircle/vifffb", blend_circle},
    {"addPressurePoint/vifff", add_pressure_point},
    {"drawPressureMap/v", draw_pressure_map},
    {"fadePressureMap/v", nothing},
    {"drawNumber/viiii", draw_number},
    {"clearDisplay/v", clear_black},
    {"clearDisplay/vi", clear_colour},
    {"displayBatteryLevel/v", nothing},
    {"sendMIDI/vi", send_midi_1},
    {"sendMIDI/vii", send_midi_2},
    {"sendMIDI/viii", send_midi_3},
    {"sendNoteOn/viii", note_on},
    {"sendNoteOff/viii", note_off},
    {"sendAftertouch/viii", aftertouch},
    {"sendCC/viii", control_change},
    {"sendPitchBend/vii", pitch_bend},
    {"sendPitchBend/viii", pitch_bend_glide},
    {"sendChannelPressure/vii", channel_pressure},
    {"addPitchCorrectionPad/viiffff", add_pitch_correction_pad},
    {"setPitchCorrectionEnabled/vb", nothing},
    {"getPitchCorrectionPitchBend/iii", nothing},
    {"setChannelRange/vbii", set_channel_range},
    {"assignChannel/ii", assign_channel},
    {"deassignChannel/vii", deassign_channel},
    {"getControlChannel/i", control_channel},
    {"useMPEDuplicateFilter/vb", duplicate_filter},
    {"getSensorValue/iii", sensor_value},
    {"handleTouchAsSeaboard/vi", nothing},
    {"setPowerSavingEnabled/vb", power_saving},
    {"getLocalConfig/ii", local_config},
    {"setLocalConfig/vii", set_local_config},
    {"requestRemoteConfig/vii", request_remote_config},
    {"setRemoteConfig/viii", set_remote_config},
    {"setLocalConfigItemRange/viii", set_local_config_range},
    {"setLocalConfigActiveState/vibb", set_local_config_active},
    {"linkBlockIDtoController/vi", nothing},
    {"repaintControl/v", nothing},
    {"onControlPress/vi", nothing},
    {"onControlRelease/vi", nothing},
    {"initControl/viiiiiiiii", nothing},
    {"setButtonMode/vii", nothing},
    {"setButtonType/vii", nothing},
    {"setButtonMinMaxDefault/viiii", nothing},
    {"setButtonColours/viiii", nothing},
    {"setButtonTriState/vii", nothing},
    {"padControllerInitDefault/vb", nothing},
    {"padControllerReset/v", nothing},
    {"padControllerRegenDefault/v", nothing},
    {"padControllerRepaint/v", nothing},
    {"padControllerDrawPad/vi", nothing},
    {"setUseDefaultKeyHandler/vb", default_key_handler},
    {"setUseDefaultKeyHandler/vbb", default_key_handler_2},
    {"localHasMIDIOutPort/b", nothing},
    {"setLED/viii", set_led},
    {"blendLED/viii", blend_led},
};

/* The slow path's call of native i, whose arguments from sp on are not direct
 * reads: the words it reads, copied in order through the map, as it reads them
 * before anything else, then it on the copy. Those that read as they go read
 * through the map themselves.
 */
uint32_t lumi_vm_native_checked(lumi_vm_call *c, unsigned int i, uint32_t context, uint32_t sp)
{
    lumi_vm_native_call *call = lumi_vm_natives[i].call;
    uint32_t words[9], k = 0, count = c->vm->arguments[i]; /* 9: initControl's, the most */

    /* Zeroed one by one: an initialiser is a call to the memory-clearing helper. */
    words[0] = words[1] = words[2] = words[3] = words[4] = words[5] = words[6] = words[7] = words[8] = 0;

    if (call == fill_pixel_native)
        return fill_pixel_native_checked(c, context, sp);
    if (call == blend_pixel_native)
        return blend_pixel_native_checked(c, context, sp);
    if (call == deassign_channel)
        return deassign_channel_checked(c, context, sp);
    if (call == set_led)
        return set_led_checked(c, context, sp);
    if (call == blend_led)
        return blend_led_checked(c, context, sp);
    if (call == nothing)
        count = 0;
    else if (call == sensor_value)
        count = 1; /* the key alone */
    else if (call == add_pressure_point)
        k = 1; /* not the index */
    else if (call == add_pitch_correction_pad)
        k = 2; /* not the first two */
    for (; k < count && k < sizeof words / sizeof words[0]; ++k)
        words[k] = call == assign_channel ? get8(c, sp + 4 * k) : get32(c, sp + 4 * k);
    if (!ok(c))
        return 0; /* stopped at a read, as stock's native would be */
    return call(c, context, sp, (const uint8_t *)words);
}

const char *lumi_vm_native_name(unsigned int index)
{
    return lumi_vm_natives[index].name;
}

#else
typedef int lumi_vm_natives_unused;
#endif
