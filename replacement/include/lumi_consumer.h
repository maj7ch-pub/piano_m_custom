/* Stock's 1 ms key task (0x080262C0). With a host program in charge it builds
 * a report to the host in a 256-byte BLOCKS packet (lumi_packet_large): the
 * cluster topology, else the config table; the program's acknowledgement; the
 * button edges. Then, for each new frame of the scan ring, it decodes the
 * frame (lumi_sensor_decode, with references taken once from the scan's
 * startup samples), copies it where the VM and task 5 read it, and runs the key
 * passes. Last, the activity time, the LED brightness, and the report sent.
 *
 * Stock baseline (docs/STOCK_QUIRKS.md, T series):
 * - The ring's backlog is counted once, unmasked: producer - consumer - 1,
 *   plus 4 when negative, so indices from 4 on only change the count. An
 *   iteration that finds the consumer one behind the producer (compared
 *   unmasked) runs the key passes on the last decoded frame again.
 * - The topology goes out at most 6 records and 24 links per report. A round
 *   starts on the host's request at most once a second and sends its first
 *   batch at once; the others wait until 32 ms after the round started, then
 *   go one per call (the last batch's time is kept, not read here). When names
 *   or versions are due with the record and link counts at 0, records and
 *   links go again without a header, after an inline room check. The end
 *   message follows only a full batch, with no room check. A string's length
 *   counts its first zero byte.
 * - The config table goes out every 107 ms, at most 5 entries per report; its
 *   start message alone does not make the report go.
 * - The acknowledgement repeats each time its countdown runs out, the period
 *   growing by 100 while below 1000; the report goes even when it had no room.
 *
 * Here LUMI_KEYS_UNSUPPORTED where stock reads or writes outside its state: a
 * decode from an address no slot has (a consumer index that is not a slot
 * modulo 2^27, as stock's address wraps), a topology record or uid read
 * past the image, a startup sample above 4095, a report past its 256 bytes.
 * Huge backlogs from such indices run as long as stock's. LUMI_KEYS_INVALID
 * for a NULL pointer (with nothing done) and where lumi_sensor_decode rejects
 * a frame, as lumi_keys_step does. A failed status, also a hook's, stops the
 * task there with the work so far kept.
 */
#ifndef LUMI_CONSUMER_H
#define LUMI_CONSUMER_H

#include "lumi_packet.h"
#include "lumi_scan.h"
#include "lumi_vm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    lumi_sensor_pair decoded[LUMI_SENSOR_KEYS]; /* 0x2000C13C: the last decoded frame */
    lumi_sensor_pair pairs[LUMI_SENSOR_KEYS];   /* 0x20004448: its copy, which task 5 reads */
    float reference[3];                         /* 0x200101C4 */
    uint8_t ready;                              /* 0x20010230: the references are taken */
    uint16_t frames;                            /* 0x2000126C: reports, 0 past 47 */
    uint8_t send;                               /* 0x2000126E: the report goes */
    uint8_t button_changed[3];                  /* 0x200013E6 */
    uint8_t button_down[3];                     /* 0x20001270 */
    uint32_t topology_started;                  /* 0x20004434: ms */
    uint32_t topology_sent;                     /* 0x20004438: ms */
    float brightness;                           /* 0x20000064: the LEDs' */
    lumi_packet_large packet;                   /* the report: stock's stack buffer */
} lumi_consumer;

/* What stock calls that lives elsewhere. Each returns a LUMI_KEYS_* status. */
typedef struct {
    void *context;
    /* Stock 0x08026584..0x0802661A: key passes 0 and 1 over the 24 keys with
     * the report packet, then the channel pressure. */
    int (*frame)(void *context, lumi_consumer *consumer);
    /* Stock's router 0x0802AB30. */
    int (*send)(void *context, const uint8_t *message, uint16_t length);
} lumi_consumer_hooks;

/* What stock reads and changes besides its own state. All are required. */
typedef struct {
    lumi_scan *scan;
    lumi_topology *topology;
    lumi_config *config;
    lumi_vm *vm;                  /* api, power; in its image the acknowledgement
                                   * (0x2000400C) and initialise/v (0x20004013) */
    lumi_midi_in *in;             /* device, topology request, activity */
    const lumi_keys *keys;        /* the key states */
    lumi_sensor_pair *sides;      /* the VM's split copy (0x20004554, 0x200045B4) */
    const lumi_consumer_hooks *hooks;
    uint32_t tick;                /* stock 0x200102F8, ms */
} lumi_consumer_env;

/* Stock's boot state: brightness 1, the rest 0. */
void lumi_consumer_init(lumi_consumer *consumer);

int lumi_consumer_task(lumi_consumer *consumer, const lumi_consumer_env *env);

#ifdef __cplusplus
}
#endif

#endif
