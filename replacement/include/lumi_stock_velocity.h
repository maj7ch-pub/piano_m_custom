/* Original implementation of observed 1.3.9 velocity equations. Not a new
 * response curve, detector, calibration-store reader or firmware emulator.
 */
#ifndef LUMI_STOCK_VELOCITY_H
#define LUMI_STOCK_VELOCITY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float minimum, maximum;
    float lower_shape, upper_shape;
} lumi_stock_velocity;

typedef struct {
    float slope, trimmed_minimum, trimmed_maximum;
    float second_input, mapped;
    uint8_t byte;
} lumi_stock_velocity_result;

/* Constructor defaults for key 0..23, not values read from a real device. */
int lumi_stock_velocity_init(lumi_stock_velocity *curve, unsigned int key);

/* One call at the stock mapper boundary. slope is the filtered change per scan
 * interval, NOT physical speed or MIDI. Updates historical extrema on success.
 * Preserves float32 operation order, explicit fused operations, and the stock
 * unsigned conversion -> low byte -> clamp order. Requires RN IEEE float32;
 * does not emulate FPSCR flags, denormal/NaN modes or arbitrary FP exceptions.
 * Nonfinite/degenerate inputs return 0 with outputs/state unchanged.
 * Build with -ffp-contract=off (only explicitly fused operations may fuse).
 */
int lumi_stock_velocity_map(lumi_stock_velocity *curve, float slope, uint8_t sensitivity,
                            lumi_stock_velocity_result *out);

#ifdef __cplusplus
}
#endif
#endif
