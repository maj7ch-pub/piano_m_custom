/* Stock's start-up constructor (0x0802EA8C) as typed calls on the
 * application's objects: stock's phases in stock's order, with its accesses
 * outside RAM in stock's order (the GPIOB read, the store's reads and erases,
 * the stored program's reads and Block Config's), and its RAM writes where
 * stock makes them or where no access between the two points touches their
 * bytes. Zero writes onto the zeroed objects need no code.
 *
 * Its record: rea/application-validation/construct-direct-design.md; the check
 * against the address-map constructor: scripts/construct_direct_differential.py.
 */
#include "lumi_application_state.h"
#include "lumi_vm_core.h"

#define GPIOB_BSRR 0x40020418u
#define NORDIC_BSRR 0x2Cu /* 0x20000094 in the Nordic block: GPIOB's BSRR as read */
#define OTG_FS 0x40040000u

int lumi_application_construct(const lumi_boot_bus *bus, const uint8_t *builtin,
                               const volatile uint8_t *store_flash)
{
    const float reference[3] = {0};
    lumi_vm_env env = lumi_state_vm_env;
    uint32_t bsrr;
    unsigned int i;
    int status;

    /* The MIDI output's port table and sounding notes, the BSRR word (which
     * reads 0), the buttons. */
    lumi_midi_out_init_ports(&lumi_state_out);
    bsrr = bus->read(bus->context, GPIOB_BSRR);
    for (i = 0; i < 4; ++i)
        lumi_state_nordic.block[NORDIC_BSRR + i] = (uint8_t)(bsrr >> 8 * i);
    lumi_buttons_init(&lumi_state_buttons);
    lumi_topology_init(&lumi_state_topology);
    /* The VM object with its native ids and table words, and no Block Config
     * slot (0xFF; lumi_vm_init leaves 0); the RPN state, the output's filter,
     * channels and bends, the chord slots. */
    lumi_vm_init(&lumi_state_vm);
    lumi_state_vm.image[VM_SLOT - LUMI_VM_OBJECT] = 0xFF;
    lumi_midi_in_init_rpn(&lumi_state_in);
    lumi_midi_out_init_filter(&lumi_state_out);
    lumi_chord_init(&lumi_state_chord);
    lumi_store_init(&lumi_state_store, &lumi_state_store_bus);
    lumi_store_boot_erase(&lumi_state_store);
    /* The loader: the VM reset reads the service's tick. */
    lumi_config_init(&lumi_state_config);
    env.tick = lumi_state_service.tick;
    if ((status = lumi_vm_boot_load(&lumi_state_vm, &env, builtin, store_flash)) != LUMI_KEYS_OK)
        return status;
    if ((status = lumi_live_ui(&lumi_state_live)) != LUMI_KEYS_OK)
        return status;
    /* The keys from their config, the scan ring empty. */
    if ((status = lumi_keys_init(&lumi_state_keys, &lumi_state_keys.config, reference)) != LUMI_KEYS_OK)
        return status;
    lumi_state_scan.producer = 1;
    lumi_midi_out_init_leds(&lumi_state_out);
    lumi_state_vm.scale_leds = 0;
    lumi_leds_init(&lumi_state_leds);
    lumi_state_in.usb_base = OTG_FS;
    return LUMI_KEYS_OK;
}
