/* Stock's button edge from the Nordic link (0x0802464C, docs/STM32_CONTRACT.md
 * section 25): the SysEx handler passes the Nordic's button messages here
 * (78 3D 35, 3C and 3D). After the first 200 ms it records the edge for the
 * key task, stamps the activity time and queues a LittleFoot button event
 * (0x0802C6AC, id 4); button 0 goes down while buttons 1 and 2 are held: the
 * factory reset instead.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, N series):
 * - An edge while the tick is at most 199 ms is dropped.
 * - Button 0 queues two events: the power button's (-1), then its own.
 * - After the factory reset, button 0's next release is swallowed: no event,
 *   no word. A press in between queues as usual and keeps that pending.
 * - The key task's bytes and the activity time are written before any of
 *   that, also on the reset and on the swallowed release.
 * - A press of button 1 or 2 first runs lighting's overlay object
 *   (0x0802C6E0), which zeroes it on its first use.
 * - Buttons 1 and 2's words are written and never read.
 *
 * Here LUMI_KEYS_UNSUPPORTED for a button above 2 once the tick is past 199:
 * stock writes past the key task's three-byte arrays. LUMI_KEYS_INVALID for a
 * NULL pointer, with nothing done. A failed status, a hook's, stops the edge
 * there with the work so far kept.
 */
#ifndef LUMI_BUTTONS_H
#define LUMI_BUTTONS_H

#include "lumi_keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_BUTTONS 3
#define LUMI_BUTTONS_EVENT 4 /* the LittleFoot event id */

typedef struct {
    uint32_t down[LUMI_BUTTONS]; /* 0x2001044C: each button's last queued edge; task 4 reads button 0's */
    uint8_t reset_held;          /* 0x2000C13A: button 0's release after a factory reset is due */
} lumi_buttons;

/* What stock calls that lives elsewhere. Each returns a LUMI_KEYS_* status. */
typedef struct {
    void *context;
    /* Stock 0x0802C494, LittleFoot's event queue. */
    int (*event)(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c);
    /* Stock 0x0802E0D8, the factory reset. */
    int (*factory_reset)(void *context);
    /* Stock 0x0802C6E0: lighting's overlay object (lumi_lighting_overlay). */
    int (*overlay)(void *context);
} lumi_buttons_hooks;

/* What the edge reads and changes besides its own state. All are required. */
typedef struct {
    uint8_t *button_down;    /* 0x20001270: lumi_consumer's, LUMI_BUTTONS bytes */
    uint8_t *button_changed; /* 0x200013E6: lumi_consumer's, LUMI_BUTTONS bytes */
    uint32_t *activity;      /* 0x200012A8: lumi_midi_in's */
    uint32_t tick;           /* 0x200102F8, ms */
    const lumi_buttons_hooks *hooks;
} lumi_buttons_env;

/* Stock's state before main: zeros. */
void lumi_buttons_init(lumi_buttons *buttons);

/* Stock 0x0802464C(button, down). */
int lumi_buttons_edge(lumi_buttons *buttons, const lumi_buttons_env *env, uint32_t button, uint32_t down);

#ifdef __cplusplus
}
#endif

#endif
