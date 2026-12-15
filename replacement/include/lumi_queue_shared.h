/* Stock ring metadata on a sized address bus, without a typed queue copy. */
#ifndef LUMI_QUEUE_SHARED_H
#define LUMI_QUEUE_SHARED_H

#include "lumi_address_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stock 0x08029078. message is caller-owned data (e.g. a local SysEx packet).
 * Returns 1 when admitted, 0 when full/absent or for missing callbacks/data.
 * Metadata and buffer addresses remain bus state, including dirty indices
 * and rereads after buffer writes. No queue initializer is performed. */
int lumi_queue_sysex_shared(const lumi_address_bus *bus, uint32_t queue,
                            const uint8_t *message, uint16_t length);

#ifdef __cplusplus
}
#endif
#endif
