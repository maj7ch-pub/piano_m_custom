/* Stock's per-side pre-curve diagnostic transform. No device or image access. */
#ifndef LUMI_STOCK_TRANSFORM_H
#define LUMI_STOCK_TRANSFORM_H

#ifdef __cplusplus
extern "C" {
#endif

/* Binary32 result, round-to-nearest, gradual underflow. black != 0 selects
 * the black-key rational correction. Stock stores the two results even though
 * its note path never reads them. Nonfinite arguments retain stock behaviour.
 * range_error has the same optional projection as lumi_stock_expf below.
 */
float lumi_stock_transform(float signal, int black, int *range_error);

/* Source-built exponential used by the transform, not the host's libm expf.
 * If non-NULL, range_error receives 34 for stock's finite overflow/underflow
 * cases, else 0. It is a caller-owned projection of stock's errno write; this
 * routine does not change a C library's global errno. Floating exception flags
 * and timing are not part of this interface.
 */
float lumi_stock_expf(float value, int *range_error);

#ifdef __cplusplus
}
#endif
#endif
