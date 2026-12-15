/* TEST ONLY: linked beside the production image with ld.lld --just-symbols, at
 * a scratch address, for scripts/application_device_check.py, which loads the
 * image's bytes and this stub together. Not part of the image, which it leaves
 * unchanged. Built with -mlong-calls: the image is far from the stub.
 */
#include "lumi_application_state.h"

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
    const lumi_application_binding *b = &lumi_application;
    int status = lumi_construct_with_shared(b->constructor);

    if (status == LUMI_KEYS_OK && b->constructor_map->refusals != 0)
        status = LUMI_KEYS_UNSUPPORTED;
    return status;
}

uint32_t stub_refusals(uint32_t *first)
{
    *first = lumi_application.constructor_map->refused;
    return lumi_application.constructor_map->refusals;
}

/* construct_map_fixture_dump's view of stock's RAM, on a copy of the
 * production map: the byte (ram) and whether the map holds it (held). */
void stub_dump(uint8_t *ram, uint8_t *held)
{
    lumi_construct_map view = *lumi_application.constructor_map;
    uint32_t i;

    view.outside = NULL;
    for (i = 0; i < LUMI_CONSTRUCT_RAM_END - LUMI_CONSTRUCT_RAM; ++i) {
        view.refusals = 0;
        ram[i] = (uint8_t)lumi_construct_map_read(&view, LUMI_CONSTRUCT_RAM + i, 1);
        held[i] = view.refusals == 0;
    }
}
