/* Synthetic-address prefix fixture only. The real application entry and boot
 * entry/memory bodies run; everything after memory setup is a terminal seam. */
#include "lumi_application.h"
#include <stddef.h>

static uint32_t read_word(void *context, uint32_t address)
{
    (void)context;
    return *(volatile uint32_t *)(uintptr_t)address;
}

static void write_word(void *context, uint32_t address, uint32_t value)
{
    (void)context;
    *(volatile uint32_t *)(uintptr_t)address = value;
}

static void hang(void *context, uint32_t address)
{
    (void)context;
    (void)address;
    for (;;)
        ;
}

const uint32_t prefix_data[2] = {0x12345678u, 0x98765432u};
/* ARM-only fixture; the linker resolves the 32-bit source address. */
static const lumi_boot_copy copy = {
    (uint32_t)(uintptr_t)prefix_data, 0x20000000u, 0x20000008u
};
static const lumi_boot_zero zero = {0x20000020u, 0x20000028u};
static const lumi_boot_layout layout = {
    &copy, 1, &zero, 1,
    0x20000000u, 0x20000004u, 0x20000020u, 0x20000024u
};
static const lumi_boot_bus bus = {NULL, read_word, write_word, NULL};
static const lumi_boot_hooks hooks = {.hang = hang};
static const lumi_boot_env env = {.bus = &bus, .hooks = &hooks, .layout = &layout};
const lumi_application_binding lumi_application = {.boot_env = &env};

int lumi_application_run(const lumi_application_binding *binding)
{
    (void)binding;
    return LUMI_KEYS_OK;
}

__attribute__((noreturn)) void lumi_application_stop(int status)
{
    (void)status;
    for (;;)
        ;
}

void lumi_systick_interrupt(void) {}
void lumi_adc_interrupt(void) {}
void lumi_link_select_interrupt(void) {}
void lumi_led_dma_interrupt(void) {}
void lumi_nordic_rearm_interrupt(void) {}
void lumi_usb_interrupt(void) {}
