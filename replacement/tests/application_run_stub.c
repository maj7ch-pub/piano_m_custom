/* TEST ONLY: linked beside the production image with ld.lld --just-symbols, at
 * a scratch address, for scripts/application_run_check.py, which loads the
 * image's bytes and this stub together and calls the stub only while the image
 * is stopped at a WFI. Not part of the image, which it leaves unchanged. Built
 * with -mlong-calls: the image is far from the stub. The constructor's map is
 * test-only: the stub compiles it in (-I replacement/src).
 */
#include "lumi_application_state.h"
#include "lumi_construct_map.c"

#include <stddef.h>

/* The stock layouts the DMA addresses point into: the production object and
 * its stock address. */
const uint32_t run_leds_block = offsetof(lumi_leds, block);
const uint32_t run_leds_block_size = sizeof(((lumi_leds *)0)->block);
const uint32_t run_nordic_block = offsetof(lumi_nordic, block);
const uint32_t run_nordic_block_size = sizeof(((lumi_nordic *)0)->block);
const uint32_t run_in_leds = offsetof(lumi_midi_in, leds);
const uint32_t run_in_leds_size = sizeof(((lumi_midi_in *)0)->leds);

/* The map's bytes that no typed field holds. Nothing in the live state
 * updates them, so they are never a byte of the view. */
static lumi_construct_backing backing;

/* Stock RAM the constructor's map leaves out, which the view holds too: the
 * .data before the Nordic block, the MIDI parsers, the USB device's and the
 * MIDI input's USB state, and the parsers' buffers. Runs of a typed field's
 * bytes in stock's layout; the words below are derived. */
typedef struct {
    uint32_t begin, end;
    const void *at;
} run;

#define SPAN(type, first, last) (offsetof(type, last) + sizeof(((type *)0)->last) - offsetof(type, first))
_Static_assert(SPAN(lumi_usb, configuration, pending) == 0x58, "descriptor, pending counts");
_Static_assert(sizeof(((lumi_midi_in *)0)->buffer) == 0x624, "parser buffers");

static const run runs[] = {
    {0x20000004u, 0x2000005Cu, &lumi_state_usb.configuration},
    {0x2000005Cu, 0x20000060u, &lumi_state_boot.core_clock},
    {0x20000060u, 0x20000061u, &lumi_state_vm.repaint},
    {0x20000061u, 0x20000062u, &lumi_state_usb.age},
    {0x20000062u, 0x20000063u, &lumi_state_in.mode},
    {0x20000063u, 0x20000064u, &lumi_state_boot.board_variant},
    {0x20000064u, 0x20000068u, &lumi_state_consumer.brightness},
    {0x20000248u, 0x20000A48u, lumi_state_usb.buffers},
    {0x2001046Cu, 0x2001046Du, &lumi_state_in.usb_connected},
    {0x20010470u, 0x20010474u, &lumi_state_in.usb_word},
    {0x2001047Cu, 0x20010AA0u, lumi_state_in.buffer},
};

#define USB_INPUT 0x08029055u /* stock's host input callback, at 0x20000228 */
#define USB_RINGS 0x20000230u
#define USB_BUFFERS 0x20000248u
#define PARSER_BUFFERS 0x2001047Cu /* lumi_state_in.buffer */

static int byte_of(uint32_t value, uint32_t k, uint8_t *byte)
{
    *byte = (uint8_t)(value >> 8 * k);
    return 1;
}

/* Stock's parser object (0x2000015C Nordic, 0x20000198 USB) from k. */
static int parser(const lumi_midi_in_parser *p, uint32_t k, uint8_t *byte)
{
    const uint8_t tail[5] = {p->running, p->first, p->state, p->count, p->sysex};

    if (k < 4)
        return byte_of(PARSER_BUFFERS + p->offset, k, byte);
    if (k - 4 < 2)
        return byte_of(p->capacity, k - 4, byte);
    if (k - 8 < 4)
        return byte_of(p->source, k - 8, byte);
    if (k - 0xC < 2)
        return byte_of(p->length, k - 0xC, byte);
    if (k - 0xE < 5)
        return byte_of(tail[k - 0xE], 0, byte);
    return 0;
}

/* Stock's USB ring r (0x20000230 + 12 r) from k: its buffer as stock's. */
static int ring(const lumi_queue *q, uint32_t k, uint8_t *byte)
{
    uint32_t i;

    if (k < 4) {
        if (q->buffer == NULL)
            return byte_of(0, k, byte);
        for (i = 0; i < 2; ++i)
            if (q->buffer == lumi_state_usb.buffers[i])
                return byte_of(USB_BUFFERS + LUMI_USB_RING * i, k, byte);
        return 0;
    }
    if (k < 6)
        return byte_of(q->size, k - 4, byte);
    if (k < 8)
        return byte_of(q->read, k - 6, byte);
    if (k < 10)
        return byte_of(q->write, k - 8, byte);
    return 0;
}

static int extended(uint32_t address, uint8_t *byte)
{
    uint32_t i;

    for (i = 0; i < sizeof runs / sizeof runs[0]; ++i)
        if (address - runs[i].begin < runs[i].end - runs[i].begin) {
            *byte = ((const uint8_t *)runs[i].at)[address - runs[i].begin];
            return 1;
        }
    if (address - 0x2000015Cu < 0x14)
        return parser(&lumi_state_in.nordic, address - 0x2000015Cu, byte);
    if (address - 0x20000198u < 0x14)
        return parser(&lumi_state_in.usb, address - 0x20000198u, byte);
    if (address - 0x20000228u < 4)
        return byte_of(lumi_state_usb.input_set ? USB_INPUT : 0, address - 0x20000228u, byte);
    if (address - USB_RINGS < 24)
        return ring(&lumi_state_usb.rings[(address - USB_RINGS) / 12], (address - USB_RINGS) % 12, byte);
    return 0;
}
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
        held[i] = view.refusals == 0 || extended(LUMI_CONSTRUCT_RAM + i, &ram[i]);
    }
}

/* The constructor map's view of stock's RAM on the live state, with the
 * runs above, twice: with
 * the backing all 0x00, then all 0xFF. A byte held both times with the same
 * value comes from the live state. With ram1 null: once, the backing as it is
 * (which bytes come from it does not change). */
void run_dump(uint8_t *ram0, uint8_t *held0, uint8_t *ram1, uint8_t *held1)
{
    if (ram1 == NULL) {
        dump(ram0, held0);
        return;
    }
    fill(&backing, 0x00, sizeof backing);
    dump(ram0, held0);
    fill(&backing, 0xFF, sizeof backing);
    dump(ram1, held1);
}
