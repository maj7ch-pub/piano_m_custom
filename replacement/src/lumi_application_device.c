/* The device binding: the buses over the STM32F446's memory and registers,
 * the boot env and its layout, the constructor's inputs, and
 * lumi_application. ARM only. The objects and their connections are
 * lumi_application_state.c.
 *
 * The modules address some things in stock's layout that this image does not
 * hold at stock's address:
 * - stock's application flash, 0x08020000 up to the installed metadata at
 *   0x0803CFE4: the bytes the modules read there are served from the
 *   source-built tables (stock_flash);
 * - stock's tick word 0x20010478: lumi_state_sched.tick.
 * Any other access to those two ranges stops the application
 * (LUMI_KEYS_UNSUPPORTED). Everything else is the device's own, accessed
 * directly: the settings sectors, the installed metadata, OTP, address 0 and
 * the registers.
 *
 * The constructor reads the settings sectors as memory, and GPIOB's BSRR
 * through the boot bus. The built-in program is a link-time input.
 *
 * c2.2.0 (LUMI_FIX_NATIVE) has no VM and no built-in program: no native names
 * and no program bytes are served, and the constructor gets none.
 */
#include "lumi_application_state.h"
#include "lumi_config_shared.h"
#include "lumi_construct.h"
#include "lumi_fix.h"
#include "lumi_vm_core.h"

#include <stddef.h>

#if !defined(__arm__) || !defined(__thumb__)
#error "lumi_application_device.c requires ARM Thumb"
#endif

#if !LUMI_FIX_NATIVE
/* Stock's built-in LittleFoot program, 0x08031B6E, or the program the build
 * compiles instead (build_application.py --program). Not in the source tree:
 * the build supplies it. */
extern const uint8_t lumi_device_builtin[LUMI_VM_BUILTIN_SIZE];
#define BUILTIN lumi_device_builtin
#else
#define BUILTIN NULL
#endif

/* From the linker script: .data's load address and bounds, .bss's bounds. */
extern const uint32_t lumi_data_load[];
extern uint32_t lumi_data_start[], lumi_data_end[], lumi_bss_start[], lumi_bss_end[];

#define STOCK_FLASH 0x08020000u
#define STOCK_FLASH_END 0x0803CFE4u /* the installed metadata */
#define STOCK_RAM 0x20000000u
#define STOCK_RAM_END 0x20020000u

/* Stock's flash tables the modules read, at stock's addresses. */
#define CONFIG_DEFAULTS 0x080300ACu
#define NAMES 0x08030F5Du
#define NATIVE_NAMES 0x080310F9u
#define NATIVE_NAMES_END 0x080318FFu
#define NULL_TAG 0x08031970u
#define KEY_HEADER 0x08031B0Eu
#define STORE_VTABLE 0x0803351Cu
#define PROGRAM_METHOD 0x08022889u /* the store vtable's second word */

static const char names[] = "Block Config 0\0BFS1\0littlefoot_v1";
static const char null_tag[] = "NUL";
static const uint8_t key_header[16] = {0, 5, 10, 15, 0, 5, 10, 15, 0, 5, 10, 15, 0, 5, 10, 15};

#if !LUMI_FIX_NATIVE
/* What stock's constructor registers for native i (record VM_TABLE + 12 i):
 * its name, in the blob at NATIVE_NAMES in index order (lumi_vm_native_name's
 * names), and stock's function. */
static const lumi_construct_native natives[LUMI_CONSTRUCT_NATIVES] = {
    {0x080310F9u, 0x08022975u}, {0x08031101u, 0x08025E85u}, {0x08031109u, 0x08022983u}, {0x08031111u, 0x08025ECDu},
    {0x08031119u, 0x08022475u}, {0x08031124u, 0x08025F15u}, {0x0803112Fu, 0x08022485u}, {0x08031136u, 0x08025F71u},
    {0x0803113Du, 0x08025FC9u}, {0x08031148u, 0x0802605Du}, {0x08031151u, 0x0802248Fu}, {0x08031159u, 0x080260D5u},
    {0x0803116Au, 0x08022991u}, {0x0803117Au, 0x080229A3u}, {0x08031181u, 0x080229AFu}, {0x0803118Bu, 0x080229BDu},
    {0x080311A0u, 0x080224A3u}, {0x080311B8u, 0x080224ABu}, {0x080311D7u, 0x08026105u}, {0x080311E9u, 0x080224BFu},
    {0x080311FDu, 0x08027E89u}, {0x0803120Du, 0x08027EA5u}, {0x08031221u, 0x08027EC5u}, {0x0803123Bu, 0x08027EC9u},
    {0x08031254u, 0x08027ED5u}, {0x0803126Au, 0x08027F01u}, {0x0803127Eu, 0x08027F21u}, {0x08031290u, 0x080286A1u},
    {0x080312A5u, 0x080286B1u}, {0x080312BEu, 0x080286C5u}, {0x080312D5u, 0x08027F2Du}, {0x080312F3u, 0x08027F39u},
    {0x0803130Fu, 0x08027F45u}, {0x08031324u, 0x08027F51u}, {0x08031335u, 0x08027F65u}, {0x08031347u, 0x08027F79u},
    {0x08031359u, 0x08027F85u}, {0x0803136Cu, 0x08027F91u}, {0x0803137Du, 0x08027F9Du}, {0x0803138Eu, 0x08027FA9u},
    {0x080313ADu, 0x08027FB5u}, {0x080313CCu, 0x08027FC9u}, {0x080313E7u, 0x080286D7u}, {0x080313FEu, 0x08027FD5u},
    {0x0803140Du, 0x080286E9u}, {0x0803141Bu, 0x08028007u}, {0x0803142Au, 0x08028AC1u}, {0x0803143Au, 0x080281C3u},
    {0x0803144Au, 0x08028757u}, {0x0803145Bu, 0x08028CDBu}, {0x08031477u, 0x0802877Bu}, {0x0803148Au, 0x080287E5u},
    {0x080314A1u, 0x08028745u}, {0x080314B3u, 0x08028033u}, {0x080314C5u, 0x08028C01u}, {0x080314D6u, 0x08028037u},
    {0x080314E5u, 0x08028053u}, {0x080314F5u, 0x0802806Du}, {0x0803150Bu, 0x0802ACC9u}, {0x08031517u, 0x0802ACE3u},
    {0x08031524u, 0x0802AD03u}, {0x08031532u, 0x0802B0F1u}, {0x08031542u, 0x0802B123u}, {0x08031553u, 0x0802AD7Du},
    {0x08031567u, 0x0802AD59u}, {0x08031573u, 0x0802ADC5u}, {0x08031585u, 0x08028071u}, {0x08031598u, 0x0802ADEBu},
    {0x080315B0u, 0x08028815u}, {0x080315CEu, 0x0802809Bu}, {0x080315EBu, 0x0802809Fu}, {0x0803160Bu, 0x08028D99u},
    {0x08031620u, 0x0802A189u}, {0x08031631u, 0x0802A1ABu}, {0x08031645u, 0x080288F1u}, {0x08031659u, 0x080280A3u},
    {0x08031672u, 0x08028875u}, {0x08031685u, 0x080280B7u}, {0x0803169Eu, 0x0802888Fu}, {0x080316B7u, 0x080288A1u},
    {0x080316C9u, 0x0802BD91u}, {0x080316DCu, 0x0802BAD1u}, {0x080316F4u, 0x0802BA2Fu}, {0x08031709u, 0x08028ED9u},
    {0x08031726u, 0x080288FFu}, {0x08031745u, 0x080280BBu}, {0x08031760u, 0x080280BFu}, {0x08031771u, 0x080280C3u},
    {0x08031783u, 0x080280C7u}, {0x08031797u, 0x080280CBu}, {0x080317AEu, 0x080280CFu}, {0x080317C0u, 0x080280D3u},
    {0x080317D2u, 0x080280D7u}, {0x080317EFu, 0x080280DBu}, {0x08031806u, 0x080280DFu}, {0x0803181Cu, 0x080280E3u},
    {0x08031838u, 0x080280E7u}, {0x0803184Du, 0x080280EBu}, {0x08031869u, 0x080280EFu}, {0x08031880u, 0x080280F3u},
    {0x08031898u, 0x08028925u}, {0x080318B3u, 0x08028941u}, {0x080318CFu, 0x08027EC1u}, {0x080318E5u, 0x080280F7u},
    {0x080318F1u, 0x08028ADFu},
};

/* The name byte at address in the blob: the names follow one another, each
 * with its terminator. */
static int native_name(uint32_t address, uint8_t *byte)
{
    unsigned int low = 0, high = LUMI_CONSTRUCT_NATIVES, middle;
    const char *name;
    uint32_t at;

    while (high - low > 1) {
        middle = (low + high) / 2;
        if (natives[middle].name <= address)
            low = middle;
        else
            high = middle;
    }
    if (address < natives[low].name)
        return 0;
    name = lumi_vm_native_name(low);
    for (at = natives[low].name; at < address; ++at)
        if (*name++ == '\0')
            return 0;
    *byte = (uint8_t)*name;
    return 1;
}
#endif

/* A byte of stock's application flash: 0 when no source-built table holds it. */
static int stock_flash(uint32_t address, uint8_t *byte)
{
    uint32_t k;

    if ((k = address - CONFIG_DEFAULTS) < LUMI_CONFIG_TABLE_BYTES)
        *byte = lumi_config_defaults_byte(k);
    else if ((k = address - NAMES) < sizeof names)
        *byte = (uint8_t)names[k];
#if !LUMI_FIX_NATIVE
    else if (address - NATIVE_NAMES < NATIVE_NAMES_END - NATIVE_NAMES)
        return native_name(address, byte);
#endif
    else if ((k = address - NULL_TAG) < sizeof null_tag - 1)
        *byte = (uint8_t)null_tag[k];
    else if ((k = address - KEY_HEADER) < sizeof key_header)
        *byte = key_header[k];
#if !LUMI_FIX_NATIVE
    else if ((k = address - LUMI_VM_BUILTIN) < LUMI_VM_BUILTIN_SIZE)
        *byte = lumi_device_builtin[k];
#endif
    else if ((k = address - (STORE_VTABLE + 4)) < 4)
        *byte = (uint8_t)(PROGRAM_METHOD >> (8 * k));
    else
        return 0;
    return 1;
}

static __attribute__((noreturn)) void refuse(void)
{
    lumi_application_stop(LUMI_KEYS_UNSUPPORTED);
}

/* Stock's udf #255 in the store's entry walk (0x08029AC6). */
static __attribute__((noreturn)) void trap(void *context)
{
    (void)context;
    __asm__ volatile("udf #255");
    __builtin_unreachable();
}

/* The device's own memory and registers. A 2- or 4-byte access can be
 * unaligned, as stock's; the M4 allows it outside the registers, and with
 * unaligned access enabled the compiler emits one LDR/LDRH/STR/STRH. */
typedef struct __attribute__((packed)) { uint16_t value; } unaligned16;
typedef struct __attribute__((packed)) { uint32_t value; } unaligned32;

static uint32_t load(uint32_t address, unsigned int size)
{
    if (size == 1)
        return *(const volatile uint8_t *)(uintptr_t)address;
    if (size == 2)
        return ((const volatile unaligned16 *)(uintptr_t)address)->value;
    return ((const volatile unaligned32 *)(uintptr_t)address)->value;
}

static void store(uint32_t address, unsigned int size, uint32_t value)
{
    if (size == 1)
        *(volatile uint8_t *)(uintptr_t)address = (uint8_t)value;
    else if (size == 2)
        ((volatile unaligned16 *)(uintptr_t)address)->value = (uint16_t)value;
    else
        ((volatile unaligned32 *)(uintptr_t)address)->value = value;
}

/* Stock's address space as the device has it. */
static uint32_t stock_read(void *context, uint32_t address, unsigned int size)
{
    uint32_t value = 0;
    uint8_t byte;
    unsigned int i;

    (void)context;
    if (address - STOCK_FLASH < STOCK_FLASH_END - STOCK_FLASH) {
        for (i = 0; i < size; ++i) {
            if (!stock_flash(address + i, &byte))
                refuse();
            value |= (uint32_t)byte << (8 * i);
        }
        return value;
    }
    if (address == LUMI_MIDI_IN_TICK && size == 4)
        return lumi_state_sched.tick;
    if (address - STOCK_RAM < STOCK_RAM_END - STOCK_RAM)
        refuse();
    return load(address, size);
}

static void stock_write(void *context, uint32_t address, unsigned int size, uint32_t value)
{
    (void)context;
    if (address - STOCK_FLASH < STOCK_FLASH_END - STOCK_FLASH || address - STOCK_RAM < STOCK_RAM_END - STOCK_RAM)
        refuse();
    store(address, size, value);
}

static void stock_write_word(void *context, uint32_t address, uint32_t value)
{
    stock_write(context, address, 4, value);
}

const lumi_midi_in_bus lumi_state_in_bus = {NULL, stock_read, stock_write_word};
const lumi_store_bus lumi_state_store_bus = {NULL, stock_read, stock_write_word, trap};

/* The registers, and the boot's RAM set-up. */
static uint32_t mmio_read(void *context, uint32_t address)
{
    (void)context;
    return *(const volatile uint32_t *)(uintptr_t)address;
}

static void mmio_write(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    *(volatile uint32_t *)(uintptr_t)address = value;
}

static void mmio_write_byte(void *context, uint32_t address, uint8_t value)
{
    (void)context;
    *(volatile uint8_t *)(uintptr_t)address = value;
}

static const lumi_boot_bus boot_bus = {NULL, mmio_read, mmio_write, mmio_write_byte};
static const lumi_scan_bus scan_bus = {NULL, mmio_read, mmio_write};
static const lumi_leds_bus leds_bus = {NULL, mmio_read, mmio_write, mmio_write_byte};
static const lumi_nordic_bus nordic_bus = {NULL, mmio_read, mmio_write, mmio_write_byte};
const lumi_usb_bus lumi_state_usb_bus = {NULL, mmio_read, mmio_write, mmio_write_byte};
const lumi_service_bus lumi_state_service_bus = {NULL, mmio_read, mmio_write, mmio_write_byte};

/* The DMA addresses are the blocks' own. */
const lumi_leds_env lumi_state_leds_env = {
    (uint32_t)(uintptr_t)lumi_state_leds.block, &lumi_state_in.leds[0][0], &leds_bus,
};
const lumi_nordic_env lumi_state_nordic_env = {(uint32_t)(uintptr_t)lumi_state_nordic.block, &nordic_bus};

/* Stock's .data first and last words, which the memory set-up checks; the
 * linker script puts them first and last in .data. */
static __attribute__((section(".lumi_data_first"), used)) uint32_t data_first = 0x12345678u;
static __attribute__((section(".lumi_data_last"), used)) uint32_t data_last = 0x98765432u;

/* As stock's tables: each with an empty entry after it. */
static const lumi_boot_copy copy[2] = {
    {(uint32_t)(uintptr_t)lumi_data_load, (uint32_t)(uintptr_t)lumi_data_start, (uint32_t)(uintptr_t)lumi_data_end},
    {(uint32_t)(uintptr_t)lumi_data_load, 0x10000000u, 0x10000000u},
};
static const lumi_boot_zero zero[2] = {
    {(uint32_t)(uintptr_t)lumi_bss_start, (uint32_t)(uintptr_t)lumi_bss_end},
    {0x10000000u, 0x10000000u},
};
static const lumi_boot_layout layout = {
    copy, 2, zero, 2,
    (uint32_t)(uintptr_t)lumi_data_start, (uint32_t)(uintptr_t)(lumi_data_end - 1),
    (uint32_t)(uintptr_t)lumi_bss_start, (uint32_t)(uintptr_t)(lumi_bss_end - 1),
};

static uint32_t tick(void *context)
{
    (void)context;
    return lumi_state_sched.tick;
}

static void rows_output(void *context)
{
    (void)context;
    lumi_scan_rows_output(&scan_bus);
}

/* Stock's main loop WFI (0x08021170). */
static int wait(void *context)
{
    (void)context;
    __asm__ volatile("wfi");
    return 0;
}

/* Stock's b . at address. */
static void hang(void *context, uint32_t address)
{
    (void)context;
    (void)address;
    for (;;)
        ;
}

/* Context: the heartbeat's, task 8's binding. */
static const lumi_boot_hooks boot_hooks = {
    (void *)&lumi_state_tasks_binding, tick, lumi_boot_delay, rows_output, lumi_task_heartbeat, wait, hang,
};

/* lumi_application_run sets the constructor walk itself. */
static const lumi_boot_env boot_env = {
    &boot_bus, &boot_hooks, &lumi_state_sched, &lumi_state_in, &lumi_state_scan, &lumi_state_consumer,
    lumi_state_tasks, NULL, 0, NULL, 0, &layout,
};

/* Stock's constructor: the settings sectors as memory. */
static int construct(void)
{
    return lumi_application_construct(&boot_bus, BUILTIN, (const volatile uint8_t *)0x08004000u);
}

const lumi_application_binding lumi_application = {
    lumi_application_state_start, &lumi_state_boot, &boot_env, construct,
    &lumi_state_leds, &lumi_state_leds_env, &lumi_state_nordic, &lumi_state_nordic_env,
    &lumi_state_usb, &lumi_state_usb_env, NULL,
};
