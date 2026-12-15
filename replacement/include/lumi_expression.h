/* Native transfer functions from the owner's CustomRoliPianoM.littlefoot.
 * Owner-specific behaviour, NOT the stock sensor/calibration algorithm.
 * No scheduler, MIDI routing, channel allocation, persistence or device I/O.
 */
#ifndef LUMI_EXPRESSION_H
#define LUMI_EXPRESSION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t velocity_min, velocity_max; /* 0..127, strictly increasing */
    uint16_t pressure_min, pressure_max; /* 0..127, strictly increasing */
    uint16_t bend_min, bend_max;         /* 0..8192, strictly increasing */
    uint16_t pressure_throttle, bend_throttle; /* app settings 1..24 */
    uint16_t pitch_range;               /* app's configured semitones, 1..96 */
} lumi_expression_config;

typedef struct {
    lumi_expression_config config;
    uint32_t pressure_reciprocal_q20, bend_reciprocal_q17;
    uint32_t pressure_rate_q8, bend_rate_q8; /* units per millisecond */
} lumi_expression;

/* Prepare a mapping. Returns 0 for invalid config, leaving mapping unchanged;
 * returns 1 otherwise. Does not silently reorder or change the caller's config.
 * Floats are used only here, to match the app's throttle-setting conversion.
 */
int lumi_expression_init(lumi_expression *mapping, const lumi_expression_config *config);

/* Mapping must have been initialized successfully. Inputs are post-stock-style
 * key-event values, NOT raw ADC samples. Each result is clamped to MIDI range.
 * Reciprocal truncation follows the app, including its endpoint rounding.
 * Products use 64 bits to avoid the script's narrow-range signed-overflow risk.
 */
uint8_t lumi_expression_velocity(const lumi_expression *mapping, uint8_t input);
uint8_t lumi_expression_pressure(const lumi_expression *mapping, uint8_t input);
uint16_t lumi_expression_bend(const lumi_expression *mapping, uint16_t input);

/* A rate limiter, not an event loop. Caller supplies elapsed milliseconds and
 * may call at acquisition cadence; no fixed callback delay is inserted here.
 * Current/goal are clamped to the 14-bit domain. Zero elapsed time does nothing.
 * The app's scheduling choices (e.g. clamping elapsed time to 1..60 ms) are NOT
 * imposed. The caller owns reset-on-strike/lift and MIDI message emission.
 */
uint32_t lumi_expression_slew_q8(uint32_t current_q8, uint16_t goal,
                                uint32_t rate_q8, uint32_t elapsed_ms);

#ifdef __cplusplus
}
#endif
#endif
