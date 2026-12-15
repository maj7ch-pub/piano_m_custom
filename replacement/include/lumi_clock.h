/* Stock's MIDI clock: the beat position that incoming MIDI clock (F8) or the
 * internal tempo advances, the transport (FA start, FB continue, FC stop, F2
 * song position) and the tempo that follows an external clock. Its 16th, beat
 * and bar events go to stock's LittleFoot queue.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md):
 * - A song position counts quarter notes, not MIDI 16ths, and fires the 16th
 *   and beat events at once, measuring a beat from the pulse time so far.
 * - F8 pulses whether or not the clock is external.
 * - Following an external clock writes the measured tempo into config 26;
 *   the internal clock later resumes at that tempo. Stop leaves the period
 *   the external clock set until the next tempo update.
 * - The internal sum of pulse times is never cleared.
 */
#ifndef LUMI_CLOCK_H
#define LUMI_CLOCK_H

#include "lumi_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stock's LittleFoot event queue (0x0802C494): an id and three arguments. */
typedef struct {
    void *context;
    void (*push)(void *context, uint32_t id, uint32_t a, uint32_t b, uint32_t c);
} lumi_event_queue;

#define LUMI_CLOCK_EVENT_SIXTEENTH 6 /* the 16th in the bar just completed */
#define LUMI_CLOCK_EVENT_BEAT 7      /* the beat in the bar just completed */
#define LUMI_CLOCK_EVENT_BAR 8       /* the bars completed */

/* Stock's clock object 0x20000170. */
typedef struct {
    uint8_t external;      /* +0: following MIDI clock */
    uint16_t tempo8;       /* +2: tempo x 8 */
    uint8_t beats_per_bar; /* +4: 4, never changed */
    int8_t pulse;          /* +5: the pulse in the 16th, 0..5 */
    uint8_t sixteenth;     /* +6: the 16th in the beat, 0..3 */
    uint16_t beats;        /* +8: beats counted */
    uint16_t beat;         /* +0xA: the beat in the bar */
    uint32_t ticks;        /* +0x10: 10 kHz ticks since the last pulse */
    uint32_t sum;          /* +0x14: pulse times summed over the beat */
    uint32_t period;       /* +0x18: the internal pulse period in ticks */
    uint8_t stopped;       /* +0x1C: written, never read */
    uint16_t carry;        /* not stock's, in its padding. LUMI_FIX_K1: how late the last internal
                            * pulse came, in ticks x tempo */
} lumi_clock;

/* Stock's boot state: internal, 120 bpm, period 208, at the start. */
void lumi_clock_init(lumi_clock *clock);

/* The clock functions check no pointer. */

/* Stock 0x08028270, every 10 kHz tick. */
void lumi_clock_tick(lumi_clock *clock);

/* Stock 0x0802C4DC: one of 24 pulses per beat. */
void lumi_clock_pulse(lumi_clock *clock, const lumi_event_queue *events);

/* The clock's part of stock's 1 kHz phase (0x0802D3D4): an internal pulse
 * once the ticks reach the period.
 */
void lumi_clock_ms(lumi_clock *clock, const lumi_event_queue *events);

/* Stock 0x08028DB4, every 10 ms: external, config 26 = the measured tempo
 * through the bounded setter; internal, the period from config 26.
 */
void lumi_clock_tempo(lumi_clock *clock, lumi_config_table *table);

/* The transport branch of stock's MIDI input (0x0802C594): F2, F8, FA, FB
 * and FC. 1 when the status is one of them, else 0 with nothing done.
 */
int lumi_clock_message(lumi_clock *clock, uint8_t status, uint8_t data1, uint8_t data2,
                       const lumi_event_queue *events);

#ifdef __cplusplus
}
#endif

#endif
