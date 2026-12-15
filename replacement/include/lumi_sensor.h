/* Original, hardware-independent preprocessing of the observed lightkey scan.
 * This is NOT key detection or a persistent-calibration format/driver.
 */
#ifndef LUMI_SENSOR_H
#define LUMI_SENSOR_H

#include "lumi_fix.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { LUMI_SENSOR_KEYS = 24, LUMI_SENSOR_SAMPLES = 48, LUMI_SENSOR_PHASES = 3 };

typedef struct {
    uint16_t sample[LUMI_SENSOR_PHASES][LUMI_SENSOR_SAMPLES];
} lumi_sensor_frame;

typedef struct {
    float side[2]; /* scan-order pair; not yet a proven physical left/right map */
#if LUMI_FIX_V7_V8_STATE
    /* Phase 2, two thirds of a frame after side[]'s phase 0. With a side present under V7, the
     * larger side's force made as side[]'s is (normalized by phase 1); otherwise the larger
     * gate reading, 0..50 when neither side is present. */
    float later;
#endif
} lumi_sensor_pair;

/* Convert the initial 48 reference samples to the three electrical-reference
 * values used by decoding. These are volatile startup measurements, NOT the
 * device's saved calibration. Returns 1 on success, 0 on invalid input.
 * Outputs stay unchanged on failure. Samples must be 12-bit ADC values.
 */
int lumi_sensor_reference(const uint16_t samples[LUMI_SENSOR_SAMPLES], float out[3]);

/* As stock's key task 0x080262C0 computes them: in place, each lane's running
 * average starting from the value already stored there (0 at boot, giving
 * lumi_sensor_reference). Returns 1 on success, 0 on invalid input, with the
 * references unchanged.
 */
int lumi_sensor_reference_update(const uint16_t samples[LUMI_SENSOR_SAMPLES], float reference[3]);

/* Decode a complete three-phase frame into 24 scan-order sensor pairs. The
 * caller supplies reference values from lumi_sensor_reference (or a fixture).
 * Returns 1 on success, 0 on invalid/unsupported input; output is unchanged on
 * failure. Input, references and output must not overlap.
 * Ordinary finite inputs follow the recovered equations; invalid arithmetic
 * is rejected rather than copying the vendor's float-to-uint/mask behaviour.
 * Explicit FMA sites follow the observed instructions; FPSCR exception/mode
 * behaviour and out-of-range wrapping are not emulated. No real sensor captures
 * have been tested. Build with -ffp-contract=off.
 */
int lumi_sensor_decode(const lumi_sensor_frame *frame, const float reference[3],
                       lumi_sensor_pair out[LUMI_SENSOR_KEYS]);

#ifdef __cplusplus
}
#endif
#endif
