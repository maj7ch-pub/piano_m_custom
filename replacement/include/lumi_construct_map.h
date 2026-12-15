/* Stock's RAM addresses, as the constructor and its shared-bus callees use
 * them, on the application's typed state. Construction time only: those
 * modules run inside lumi_construct_with_shared and nowhere else; the running
 * application uses the typed state directly.
 *
 * Each stock byte the constructor can reach has one owner: a typed field of
 * the same width and byte order, the VM's own map (lumi_vm_get/set), a value
 * derived from a typed field, a constant, or the backing below for the bytes
 * the typed state does not hold. Anything else is refused: a read returns 0,
 * a write changes nothing (but in an access that spans owners, the bytes
 * before a refused VM or ring byte stay written), and the map counts the
 * refusal. A construction with a refusal has not built the application's
 * state.
 *
 * Pointer values the constructor stores in stock RAM stay bus values in the
 * backing; the typed state keeps its own pointers, which the map does not
 * write. See rea/application-validation/construct-map-inventory.md.
 */
#ifndef LUMI_CONSTRUCT_MAP_H
#define LUMI_CONSTRUCT_MAP_H

#include "lumi_address_bus.h"
#include "lumi_buttons.h"
#include "lumi_config.h"
#include "lumi_consumer.h"
#include "lumi_leds.h"
#include "lumi_lighting.h"
#include "lumi_nordic.h"
#include "lumi_scan.h"
#include "lumi_service.h"
#include "lumi_store.h"
#include "lumi_usb.h"
#include "lumi_vm.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CONSTRUCT_RAM 0x20000000u
#define LUMI_CONSTRUCT_RAM_END 0x20020000u

/* Stock bytes the constructor writes that no typed field holds. Zero before
 * construction, as stock's .bss. Records keep stock's stride; the bytes of
 * a record that a typed field holds are not used here.
 */
typedef struct {
    uint8_t ring_pad[2][2];              /* 0x20000A56, 0x20000A62: the Nordic rings' padding */
    uint8_t config_guard[4];             /* 0x20001264: the config object's first use */
    uint8_t usb_callback[4];             /* 0x200013B0: the USB leg's function */
    uint8_t api_gap[4];                  /* 0x20004430 */
    uint8_t config_sender[16];           /* 0x20004440: the config sender */
    uint8_t key_header[0x40];            /* 0x20004614 */
    uint8_t key[LUMI_SENSOR_KEYS][0x160]; /* 0x20004654: stock's key objects */
    uint8_t handler[0x90];               /* 0x2000C0AA: the key engine's handler block */
    uint8_t config_entry[LUMI_CONFIG_ENTRIES][20]; /* 0x2000C304: the entries' padding */
    uint8_t config_defaults[LUMI_CONFIG_ENTRIES * 20]; /* 0x2000CB60: the defaults' copy */
    uint8_t config_tail[3];              /* 0x2000FA3C (u16), 0x2000FA3F: before and after the memo id */
    uint8_t usb_gap[4];                  /* 0x20010464 */
    uint8_t guards[8];                   /* 0x200110C8: registration; 0x200110CC: the store */
    /* 0x200118D0: four sounding layouts, two pointers to the clock, a timing
     * block (0x200119FC) and four handler blocks (0x20011A24). */
    uint8_t pairs[0x394];
    uint8_t native[LUMI_VM_NATIVES][12]; /* 0x20011CA8: the VM's native table */
    uint8_t store_vtable[4];             /* 0x20012194 */
    uint8_t store_record[LUMI_STORE_RECORDS][0x30]; /* 0x20012198: +0x2E and +0x2F */
    uint8_t store_tail[4];               /* 0x200127A0 */
} lumi_construct_backing;

/* The application's state the constructor reaches. The VM's env names the
 * MIDI output, chord router, config, keys, decoded sides, topology, MIDI
 * input and store, and the map uses those same objects. All are required.
 * The Nordic rings must hold no buffer or the Nordic's own (stock's .bss
 * has none during construction, so its sends are dropped).
 */
typedef struct {
    lumi_vm *vm;
    const lumi_vm_env *vm_env;
    lumi_leds *leds;
    lumi_lighting *lighting;
    lumi_nordic *nordic;
    lumi_scan *scan;
    lumi_consumer *consumer;
    lumi_buttons *buttons;
    lumi_usb *usb;
    lumi_service *service;
    lumi_construct_backing *backing;
    const lumi_address_bus *outside; /* everything outside stock's RAM: flash, peripherals */
    uint32_t refusals;               /* counts refused accesses; 0 for a construction */
    uint32_t refused;                /* the first refused address */
    uint32_t hint;                   /* internal: the segment last used; any value */
} lumi_construct_map;

/* lumi_construct_env read/write over a lumi_construct_map. An access wholly
 * outside [LUMI_CONSTRUCT_RAM, LUMI_CONSTRUCT_RAM_END) goes to outside. */
uint32_t lumi_construct_map_read(void *context, uint32_t address, unsigned int size);
void lumi_construct_map_write(void *context, uint32_t address, unsigned int size, uint32_t value);

#ifdef __cplusplus
}
#endif
#endif
