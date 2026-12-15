/* Pre-curve velocity features in sensor units. No MIDI curve or key detector. */
#ifndef LUMI_VELOCITY_H
#define LUMI_VELOCITY_H

#include "lumi_sensor.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float estimate;
    float variance;
} lumi_velocity_filter;

typedef struct {
    float first, last, delta;
    float units_per_frame;
    float units_per_second; /* valid only when elapsed_us != 0 */
    uint32_t frame_intervals, elapsed_us;
} lumi_velocity_features;

/* Explicitly reset the stock-style estimator (estimate 0, variance 2).
 * The stock state machine also resets it at attack/release transitions; this
 * module deliberately does not guess those transitions from an ADC threshold.
 */
void lumi_velocity_filter_reset(lumi_velocity_filter *filter);

/* One observed filter step: measurement = 2 * max(pair); measurement noise 8.
 * Returns 0 on invalid input, leaving filter and output unchanged, else 1.
 * Outputs retain float sensor resolution, never quantized to a MIDI velocity.
 */
int lumi_velocity_filter_step(lumi_velocity_filter *filter, const lumi_sensor_pair *pair,
                              float *signal);

/* Derive unclipped features from two filtered samples. The stock attack window
 * uses samples at frame indices 0 and 4, giving four frame intervals.
 * Caller-supplied actual elapsed_us is optional (0 means unknown). Do not
 * substitute task period: a task can consume multiple acquisition frames.
 * No assumption that sensor units are millimetres, force or physical speed.
 */
int lumi_velocity_measure(float first, float last, uint32_t frame_intervals,
                          uint32_t elapsed_us, lumi_velocity_features *out);

#ifdef __cplusplus
}
#endif
#endif
