#include "lumi_velocity.h"
#include "lumi_f32.h"

#include <float.h>
#include <stddef.h>

static int finite_range(float value, float maximum)
{
    return value >= 0.0f && value <= maximum;
}

void lumi_velocity_filter_reset(lumi_velocity_filter *filter)
{
    filter->estimate = 0.0f;
    filter->variance = 2.0f;
}

int lumi_velocity_filter_step(lumi_velocity_filter *filter, const lumi_sensor_pair *pair,
                              float *signal)
{
    float measurement, gain, next;

    if (filter == NULL || pair == NULL || signal == NULL ||
        !finite_range(pair->side[0], 4095.0f) || !finite_range(pair->side[1], 4095.0f) ||
        !finite_range(filter->estimate, 8190.0f) || !finite_range(filter->variance, FLT_MAX))
        return 0;
    measurement = 2.0f * (pair->side[0] > pair->side[1] ? pair->side[0] : pair->side[1]);
    gain = filter->variance / (filter->variance + 8.0f);
    next = lumi_fma(gain, measurement - filter->estimate, filter->estimate);
    filter->estimate = next;
    filter->variance *= 1.0f - gain;
    *signal = next;
    return 1;
}

int lumi_velocity_measure(float first, float last, uint32_t frame_intervals,
                          uint32_t elapsed_us, lumi_velocity_features *out)
{
    lumi_velocity_features result;

    if (out == NULL || frame_intervals == 0 ||
        !finite_range(first, 8190.0f) || !finite_range(last, 8190.0f))
        return 0;
    result.first = first;
    result.last = last;
    result.delta = last - first;
    result.units_per_frame = result.delta / (float)frame_intervals;
    result.units_per_second = elapsed_us == 0 ? 0.0f :
                              result.delta * 1000000.0f / (float)elapsed_us;
    result.frame_intervals = frame_intervals;
    result.elapsed_us = elapsed_us;
    *out = result;
    return 1;
}
