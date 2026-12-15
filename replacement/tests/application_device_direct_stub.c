/* TEST ONLY: linked beside the production image with ld.lld --just-symbols, at
 * a scratch address, for scripts/application_device_check.py, which loads the
 * image's bytes and this stub together. Not part of the image, which it leaves
 * unchanged. Built with -mlong-calls: the image is far from the stub. The
 * constructor's map is test-only: the stub compiles it in (-I replacement/src).
 */
#include "lumi_application_state.h"
#include "lumi_construct_map.c"

#include <stddef.h>

const uint32_t stub_tick_offset = offsetof(lumi_sched, tick);
const uint32_t stub_leds_block = offsetof(lumi_leds, block);
const uint32_t stub_in_leds = offsetof(lumi_midi_in, leds);
const uint32_t stub_nordic_block = offsetof(lumi_nordic, block);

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

static const lumi_scan_bus scan_bus = {NULL, mmio_read, mmio_write};

/* The reference for the boot hooks' rows_output: the scan module's row
 * output on a plain register bus. */
void stub_rows_output(void)
{
    lumi_scan_rows_output(&scan_bus);
}

/* lumi_application.c's construct step, on the production binding. */
int stub_construct(void)
{
    return lumi_application.construct();
}

/* The map's bytes that no typed field holds. Nothing in the live state
 * updates them. */
static lumi_construct_backing backing;

/* A byte loop through a volatile pointer: the image has no memset to link a
 * recognized idiom to. */
static void fill(void *to, uint8_t value, size_t n)
{
    volatile uint8_t *d = to;

    while (n-- != 0)
        *d++ = value;
}

static void dump(uint8_t *ram, uint8_t *held)
{
    lumi_construct_map view = {
        &lumi_state_vm, &lumi_state_vm_env, &lumi_state_leds, &lumi_state_lighting, &lumi_state_nordic,
        &lumi_state_scan, &lumi_state_consumer, &lumi_state_buttons, &lumi_state_usb, &lumi_state_service,
        &backing, NULL, 0, 0, 0,
    };
    uint32_t i;

    for (i = 0; i < LUMI_CONSTRUCT_RAM_END - LUMI_CONSTRUCT_RAM; ++i) {
        view.refusals = 0;
        ram[i] = (uint8_t)lumi_construct_map_read(&view, LUMI_CONSTRUCT_RAM + i, 1);
        held[i] = view.refusals == 0;
    }
}

/* construct_map_fixture_dump's view of stock's RAM on the live state: the
 * byte (ram) and whether the map holds it (held), twice: with the backing all
 * 0x00, then all 0xFF. A byte held both times with the same value comes from
 * the live state. */
void stub_dump(uint8_t *ram0, uint8_t *held0, uint8_t *ram1, uint8_t *held1)
{
    fill(&backing, 0x00, sizeof backing);
    dump(ram0, held0);
    fill(&backing, 0xFF, sizeof backing);
    dump(ram1, held1);
}
