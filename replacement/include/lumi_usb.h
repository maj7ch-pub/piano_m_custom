/* Stock's USB device (docs/STM32_CONTRACT.md section 23): the OTG_HS core with
 * its own full-speed PHY in device mode, one USB-MIDI configuration with bulk
 * OUT 1 (host input) and bulk IN 2 (host output). Three parts: main's set-up of
 * the core (lumi_usb_start), its interrupt (lumi_usb_irq) and the service
 * task's phase B (lumi_usb_service, lumi_service's usb hook). lumi_midi_in
 * connects and disconnects (0x78 3D 32). Stock uses no vendor USB stack.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, U series):
 * - EP0 IN's maximum packet stays 0: GET_STATUS, GET_CONFIGURATION and
 *   GET_INTERFACE answer with a zero-length data stage.
 * - A refused request stalls EP0 OUT, never EP0 IN. CLEAR_FEATURE and
 *   SET_FEATURE change only a byte of halt bits, which GET_STATUS reports.
 * - GET_DESCRIPTOR sends the low byte of the shorter of wLength, taken as
 *   signed, and the descriptor: from wLength 0x8000 on, past the descriptor.
 * - Packets are written as whole words read from the data, so a packet whose
 *   length is not a multiple of 4 reads up to 3 bytes past it; IN 2 sends only
 *   whole words. Host data is tested for room by its word count.
 * - Every interrupt flag is cleared by a read-modify-write of GINTSTS.
 *
 * Where stock reads past this module's data (wLength from 0x8000 on, endpoint
 * numbers no configuration enables), LUMI_KEYS_UNSUPPORTED, which stops there.
 * LUMI_KEYS_INVALID for a NULL pointer, with nothing done.
 */
#ifndef LUMI_USB_H
#define LUMI_USB_H

#include "lumi_keys.h"
#include "lumi_queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_USB_BASE 0x40040000u       /* OTG_HS */
#define LUMI_USB_NVIC_ICPR2 0xE000E288u
#define LUMI_USB_NVIC_ISER2 0xE000E108u
#define LUMI_USB_NVIC_IPR77 0xE000E44Du /* OTG_HS's priority byte */
#define LUMI_USB_CONFIGURATION 0x52     /* the configuration descriptor's length */
#define LUMI_USB_RING 0x400

/* Stock flash 0x0803096A..0x08030AD4 in stock layout: the string and device
 * descriptors and the endpoint register tables stock indexes. */
#define LUMI_USB_FLASH 0x0803096Au
#define LUMI_USB_FLASH_SIZE 0x16A
extern const uint8_t lumi_usb_flash[LUMI_USB_FLASH_SIZE];

/* Every register access: 32-bit, but the priority byte. */
typedef struct {
    void *context;
    uint32_t (*read)(void *context, uint32_t address);
    void (*write)(void *context, uint32_t address, uint32_t value);
    void (*write_byte)(void *context, uint32_t address, uint8_t value);
} lumi_usb_bus;

/* Stock's endpoint record, 0x1C bytes. */
typedef struct {
    uint8_t num;        /* +0 */
    uint8_t is_in;      /* +1 */
    uint8_t type;       /* +3 */
    uint16_t tx_fifo;   /* +6 */
    uint32_t maxpacket; /* +8: stays 0 */
    uint32_t buffer;    /* +0xC: stock points EP0 IN's at a stack slot nothing reads; kept 0 */
    uint32_t length;    /* +0x14 */
    uint32_t count;     /* +0x18: OUT: SETUP bytes received */
} lumi_usb_endpoint;

typedef struct {
    /* 0x20000004: the configuration descriptor; lumi_usb_start sets wTotalLength */
    uint8_t configuration[LUMI_USB_CONFIGURATION];
    uint16_t ep0_left;   /* 0x20000056: EP0 IN bytes still to send, signed; below 0 none */
    uint16_t pending[2]; /* 0x20000058: IN 1 and IN 2's bytes being sent, signed; -1 idle */
    uint8_t age;         /* 0x20000061: phase-B calls since a start of frame, up to 10 */
    uint32_t ep0_data;   /* 0x20000224: stock's address of the EP0 IN data */
    uint8_t input_set;   /* 0x20000228: the host input callback is set */
    uint8_t configured;  /* 0x2000022C: the configuration value */
    /* 0x20000230: host input (OUT 1, lumi_midi_in_usb reads it) and host
     * output (IN 2, lumi_midi_out's usb queue), over buffers at 0x20000248. */
    lumi_queue rings[2];
    uint8_t buffers[2][LUMI_USB_RING];
    uint8_t halt;      /* 0x20000A48: CLEAR_FEATURE and SET_FEATURE's bit per endpoint number */
    uint8_t alternate; /* 0x20000A49 */
    uint32_t scratch;  /* 0x2000C1FC: the last word sent on IN 2 */
    lumi_usb_endpoint in[4], out[4]; /* 0x2000FA8C, 0x200102FC */
    uint32_t setup[2];      /* 0x2001042C: the request being handled */
    uint32_t setup_fifo[2]; /* 0x20010434: the last SETUP packet read */
    uint32_t state;         /* 0x20010458: lumi_usb_active as last sent; the LED task reads it */
    uint8_t notified;       /* 0x20011C65: the same, as a byte */
} lumi_usb;

/* What stock calls that lives elsewhere. */
typedef struct {
    void *context;
    /* main's wait of 50 ticks (5 ms at the 10 kHz SysTick): the word
     * 0x20006758 set to 50, which the SysTick handler counts down. */
    void (*wait)(void *context, uint32_t ticks);
    /* The host input callback (0x20000228 = 0x08029055): lumi_midi_in_usb on
     * rings[0]. Returns a LUMI_KEYS_* status. */
    int (*input)(void *context, lumi_queue *ring);
} lumi_usb_hooks;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    const uint32_t *base;     /* lumi_midi_in's usb_base, 0x20010474 */
    const uint8_t *connected; /* lumi_midi_in's usb_connected, 0x2001046C */
    uint32_t *word;           /* lumi_midi_in's usb_word, 0x20010470: counted while disconnected */
    lumi_queue *nordic;       /* the Nordic link's output ring, [0x20000068 + 4] */
    const lumi_usb_bus *bus;
    const lumi_usb_hooks *hooks;
} lumi_usb_env;

/* Stock's state before main: its .data and zeros. */
void lumi_usb_init(lumi_usb *usb);

/* Stock main's USB part, 0x08020C5A..0x08020F0C. */
int lumi_usb_start(lumi_usb *usb, const lumi_usb_env *env);

/* Stock 0x08022D5C: the OTG_HS interrupt (vector 77; vector 67, never
 * enabled, names it too). */
int lumi_usb_irq(lumi_usb *usb, const lumi_usb_env *env);

/* Stock task 3's phase B, 0x0802D3E8..0x0802D4E6. */
int lumi_usb_service(lumi_usb *usb, const lumi_usb_env *env);

/* Stock 0x080229CC (lumi_periodic's usb_active hook): *active 1 when IN 2 is
 * active (one read of DIEPCTL2) and the age is at most 9, else 0. */
int lumi_usb_active(const lumi_usb *usb, const lumi_usb_bus *bus, uint8_t *active);

#ifdef __cplusplus
}
#endif

#endif
