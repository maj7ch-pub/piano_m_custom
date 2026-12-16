/* c2.2.0 (LUMI_FIX_NATIVE, docs/fixes/v2-6.md): the state of the owner's custom program,
 * replacement/littlefoot/CustomRoliPianoM.littlefoot, run natively (src/lumi_custom.c) where
 * the VM ran it. lumi_vm holds it; the VM's initialise clears it, as the VM's program memory.
 *
 * The program's nine arrays keep the VM's heap: one run of words in declaration order, read
 * and written through a bound that gives 0 and ignores a write past the heap's 868 bytes, so
 * that an index of -1 reaches the array before it, as in the VM (keyOnNotes[-1] is
 * keyOnVelocities[23]). Its 31 globals are words; its bools hold 0 or 1.
 */
#ifndef LUMI_CUSTOM_H
#define LUMI_CUSTOM_H

#include <stdint.h>

#include "lumi_fix.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMI_CUSTOM_KEYS 24
#define LUMI_CUSTOM_HEAP 868u /* bytes: 9 arrays of 24 words, and the program's own 4 */

/* A stream's last send at frame rate. */
typedef struct {
    int32_t value; /* -1: none yet */
    uint32_t tick;
} lumi_custom_sent;

typedef struct {
    int32_t heap[LUMI_CUSTOM_HEAP / 4];
    /* The globals, the program's names in its order. */
    int32_t cluster_width_last;      /* clusterWidthLast */
    int32_t x_pos;                   /* xPos */
    int32_t current_octave;          /* currentOctave */
    int32_t current_mode;            /* currentMode */
    int32_t min_octave;              /* minOctave */
    int32_t max_octave;              /* maxOctave */
    int32_t key_on_forward;          /* keyOnStatesBitwiseForward: bit key */
    int32_t key_on_backward;         /* keyOnStatesBitwiseBackward: bit 24 - key */
    int32_t pitch_bending_key;       /* pitchBendingKeyBitwise */
    int32_t last_pitch_bender;       /* lastDetectedPitchBendingKeyIndex */
    int32_t octave_arming;           /* octaveButtonForConfigArming */
    int32_t config_armed;            /* configArmed */
    int32_t mode_mpe;                /* currentModeIsMPE */
    int32_t mode_pitch;              /* currentModeHasPitchEnabled */
    int32_t mode_pressure;           /* currentModeHasPressureEnabled */
    int32_t mode_poly;               /* currentModeIsPolyAT */
    int32_t channel_at_key;          /* lastChannelATFromKeyIndex */
    int32_t channel_at_value;        /* currentHighestChannelPressure */
    int32_t pressure_rate;           /* throttlePressure_maxChange256PerMillisecond */
    int32_t bend_rate;               /* throttlePitchBend_maxChange256PerMillisecond */
    int32_t event_loop_off;          /* disableEventLoop */
    int32_t inverse_pressure;        /* inversePressureRange_lshift20 */
    int32_t inverse_bend;            /* inversePitchBendRange_lshift17 */
    int32_t repaint_counter;         /* repaintCounter */
    int32_t octave_button_colour;    /* octaveButtonColor */
    int32_t config_page;             /* configPageCursor */
    int32_t paint_blinker;           /* configPaintBlinker */
    int32_t paint_wave;              /* configPaintWaveBlinker */
    int32_t paint_key;               /* configPaintBlinkingKeyIndex */
    int32_t paint_colour;            /* configPaintBlinkingKeyColor */
    int32_t paint_sawtooth;          /* configPaintSawtoothWave */
    /* Not the program's: a division by zero ends the handler, as the VM's error 6. */
    uint8_t fault;
#if LUMI_NATIVE_FRAME_RATE
    /* The expression sends at frame rate: each channel's bend and pressure, each key's poly
     * pressure. */
    lumi_custom_sent sent_bend[16], sent_pressure[16], sent_poly[LUMI_CUSTOM_KEYS];
#endif
} lumi_custom;

#ifdef __cplusplus
}
#endif

#endif
