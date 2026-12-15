/* lumi_live.c as the device build compiles it: one shared live view. */
#define LUMI_DEVICE 1
/* The fix switches as in the rest of the test (lumi_fix.h): a header's layout can depend on them. */
#ifndef LUMI_FIXES
#define LUMI_STOCK_EXACT 1
#endif
#include "../src/lumi_live.c"
