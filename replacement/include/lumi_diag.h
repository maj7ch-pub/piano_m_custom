/* DIAGNOSTIC BUILDS ONLY (docs/C93C_BRINGUP.md): marks a start-up leaves
 * behind, sent to the USB host as a SysEx twice a second. Nothing unless
 * LUMI_DIAG_LOG is defined on a device build. */
#ifndef LUMI_DIAG_H
#define LUMI_DIAG_H

#include <stdint.h>

#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_LOG)
void lumi_diag_mark(uint32_t value);   /* one byte, 7 bits */
void lumi_diag_word(uint32_t value);   /* 32 bits as five bytes, low first */
void lumi_diag_tick(void);             /* from SysTick */
#define LUMI_DIAG_MARK(value) lumi_diag_mark(value)
#define LUMI_DIAG_WORD(value) lumi_diag_word(value)
#define LUMI_DIAG_REG(address) (*(volatile uint32_t *)(address))
/* A mark, then the cycle counter, I2C1's SR2 and GPIOB's IDR. */
#define LUMI_DIAG_I2C(mark)                          \
    do {                                             \
        lumi_diag_mark(mark);                        \
        lumi_diag_word(LUMI_DIAG_REG(0xE0001004u));  \
        lumi_diag_mark(LUMI_DIAG_REG(0x40005418u));  \
        lumi_diag_mark(LUMI_DIAG_REG(0x40020410u) >> 6); /* PB6 and PB7 lowest */ \
    } while (0)
#else
#define LUMI_DIAG_I2C(mark) ((void)0)
#define LUMI_DIAG_MARK(value) ((void)0)
#define LUMI_DIAG_WORD(value) ((void)0)
#endif

/* LUMI_DIAG_DROPS (lost notes, 2026-11-23): counts of the places where a
 * message, event, frame or task period is dropped, sent to the USB host as
 * F0 7D 45 ... F7 when one of them moves. Nothing in the normal build. */
enum {
    LUMI_DIAG_NOTE_ON,       /* note-ons reaching the short-message route */
    LUMI_DIAG_USB_INACTIVE,  /* of them, with USB not active */
    LUMI_DIAG_NOT_MASTER,    /* of them, USB active but not the master block */
    LUMI_DIAG_FILTERED,      /* short messages the port filter refused */
    LUMI_DIAG_SEND_INACTIVE, /* the USB send's own active or master test failed */
    LUMI_DIAG_USB_PUSH,      /* the USB ring refused the event (held or full) */
    LUMI_DIAG_NORDIC_PUSH,   /* the Nordic ring refused the event */
    LUMI_DIAG_ACTIVE_CHANGE, /* the USB active test changed */
    LUMI_DIAG_VM_FULL,       /* a LittleFoot event dropped at 128 queued */
    LUMI_DIAG_SCHED_LOST,    /* a task period ended while the task was still marked */
    LUMI_DIAG_REWIND,        /* an IN transfer ended with words left in its FIFO */
    LUMI_DIAG_FRAMES,        /* frames the scan published */
    LUMI_DIAG_ITERATIONS,    /* frame iterations of the key task */
    LUMI_DIAG_VM_BUDGET,     /* the VM stopped for the call on its time budget */
    LUMI_DIAG_DROP_COUNT
};
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
extern volatile uint32_t lumi_diag_drops[LUMI_DIAG_DROP_COUNT];
#define LUMI_DIAG_DROP(i) (lumi_diag_drops[i] = lumi_diag_drops[i] + 1)
void lumi_diag_drops_report(void); /* main context: the USB service's end */
#else
#define LUMI_DIAG_DROP(i) ((void)0)
#endif

/* LUMI_DIAG_SCHED (docs/fixes/sched-1.md): what the scheduler does with each task's periods,
 * for T9, T10, T27 and T3. Counters and reads of SysTick's count only; sent to the USB host as
 * F0 7D 46 <kind> ... F7, one kind every 100 calls of the USB service, each kind about once a
 * second. Nothing in the normal build.
 *
 * Time is in SysTick counts: the tick's count times 2,250 plus what SysTick has counted of the
 * current tick (its clock is the core's over 8: 44.4 ns a count at 180 MHz). It goes on while
 * the core sleeps in the main loop's wait, which the cycle counter is not known to do. */
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
#define LUMI_DIAG_SCHED_SLOTS 10 /* LUMI_SCHED_TASKS */
#define LUMI_DIAG_SCHED_BINS 5   /* a mark's wait for its run: under 50 us, 100 us, 500 us, 1 ms, more */
typedef struct {
    /* SysTick's. */
    volatile uint32_t marked[LUMI_DIAG_SCHED_SLOTS];    /* periods ended */
    volatile uint32_t lost_run[LUMI_DIAG_SCHED_SLOTS];  /* of them, in the task's own run (T9) */
    volatile uint32_t lost_wait[LUMI_DIAG_SCHED_SLOTS]; /* of them, with the task marked and waiting */
    volatile uint32_t mark_time[LUMI_DIAG_SCHED_SLOTS]; /* when the mark now set was set */
    volatile uint8_t running;                           /* the task in its run, else 0xFF */
    /* The main loop's. */
    uint32_t runs[LUMI_DIAG_SCHED_SLOTS];
    uint32_t run_sum[LUMI_DIAG_SCHED_SLOTS], run_min[LUMI_DIAG_SCHED_SLOTS], run_max[LUMI_DIAG_SCHED_SLOTS];
    uint32_t delay_sum[LUMI_DIAG_SCHED_SLOTS], delay_max[LUMI_DIAG_SCHED_SLOTS];
    uint32_t delay_bin[LUMI_DIAG_SCHED_SLOTS][LUMI_DIAG_SCHED_BINS];
    uint32_t waits, waits_marked, wait_sum, wait_max; /* T10: the waits, those entered with a mark set */
    uint32_t phase_a;                                 /* T27: task 3's calls in phase A */
    uint32_t vm_runs, vm_stops, vm_sum, vm_max;       /* the VM part; its stops on the time budget */
    volatile uint32_t frames;                         /* T3: frames published (the scan's interrupt) */
    uint32_t iterations;                              /* T3: frames the key task took */
    uint32_t backlog[4];                              /* T3: the key task's calls by frames waiting, 3 for more */
} lumi_diag_sched_state;
extern lumi_diag_sched_state lumi_diag_sched;

uint32_t lumi_diag_sched_now(void);                         /* main context */
void lumi_diag_sched_mark(unsigned int task, uint32_t now); /* SysTick: a period ended */
uint32_t lumi_diag_sched_begin(unsigned int task);          /* before a task's run: its start */
void lumi_diag_sched_end(unsigned int task, uint32_t start);
void lumi_diag_sched_wait(void);                            /* the main loop's wait, a mark set */
void lumi_diag_sched_vm(uint32_t start);
void lumi_diag_sched_report(void);                          /* main context: the USB service's end */
#define LUMI_DIAG_SCHED_COUNT(field) (lumi_diag_sched.field = lumi_diag_sched.field + 1)
#else
#define LUMI_DIAG_SCHED_COUNT(field) ((void)0)
#endif

/* LUMI_DIAG_RAW (docs/fixes/raw-1.md): the raw conversions the key path works from, for choosing
 * a velocity and a release measurement from what the sensors read. Changes nothing the key path
 * computes. Sent to the USB host as F0 7D 47 <sequence> ... F7: a byte stream of records, eight
 * bytes for every seven. Nothing in the normal build.
 *
 * Per key, the six conversions of each frame (two sides, three phases): every frame around a
 * strike (7 frames before the attack's first, 32 from it), around the first frame without
 * contact of each run of them while held (7 before, 8 from it) and around the release (7 before,
 * 8 from it); every 4th frame of a run without contact, every 32nd while the key is down, every
 * 16th for half a second after the release. Besides: each note's strike and lift values, every
 * frame's time (TIM5, which stock clocks and leaves stopped, at the timer clock over 9), a whole
 * frame twice a second, 63 frames of one key in turn every second, and a status record every
 * second.
 *
 * The conversion's interrupt gains one read of TIM5's count and one store a frame. */
#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
extern volatile uint32_t lumi_diag_raw_stamp[4]; /* TIM5's count when each ring slot was published */
#define LUMI_DIAG_RAW_STAMP(slot) (lumi_diag_raw_stamp[slot] = *(volatile uint32_t *)0x40000C24u)
void lumi_diag_raw_frame(int slot); /* the key task, after the keys took the frame; -1: no new frame */
void lumi_diag_raw_report(void);    /* main context: the USB service's end */
#else
#define LUMI_DIAG_RAW_STAMP(slot) ((void)0)
#endif

#endif
