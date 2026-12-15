/* DIAGNOSTIC BUILDS ONLY, see lumi_diag.h. */
#include "lumi_diag.h"

#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_LOG)
#include "lumi_application_state.h"
#include "lumi_queue.h"
#include "lumi_usb.h"

#define SIZE 100u

static uint8_t marks[SIZE];
static volatile uint32_t count; /* marks made, kept or not */
static volatile uint8_t last;
static uint32_t ticks, reported, still;
static volatile uint8_t late; /* mark 0x7D: lumi_boot_late has returned */
/* Read once the marks have stopped: I2C1 CR1, SR2, SR1, CR2, CCR, TRISE; GPIOB IDR, MODER, OTYPER,
 * PUPDR, AFRL, ODR; GPIOA IDR, ODR, MODER; RCC CR, CFGR, APB1ENR. */
static const uint32_t where[] = {0x40005400u, 0x40005418u, 0x40005414u, 0x40005404u, 0x4000541Cu, 0x40005420u,
                                 0x40020410u, 0x40020400u, 0x40020404u, 0x4002040Cu, 0x40020420u, 0x40020414u,
                                 0x40020010u, 0x40020014u, 0x40020000u, 0x40023800u, 0x40023808u, 0x40023840u};
#define WORDS (sizeof where / sizeof where[0])
static uint32_t stuck[WORDS];

void lumi_diag_mark(uint32_t value)
{
    if (count < SIZE)
        marks[count] = (uint8_t)(value & 0x7Fu);
    last = (uint8_t)(value & 0x7Fu);
    if (value == 0x7Du)
        late = 1;
    count = count + 1;
}

void lumi_diag_word(uint32_t value)
{
    unsigned int i;

    for (i = 0; i < 5; ++i)
        lumi_diag_mark(value >> (7 * i));
}

static uint32_t put(uint8_t *m, uint32_t n, uint32_t value)
{
    unsigned int i;

    for (i = 0; i < 5; ++i)
        m[n++] = (uint8_t)((value >> (7 * i)) & 0x7Fu);
    return n;
}

/* F0 7D 44, the count, the last mark, the registers, the marks, F7. */
void lumi_diag_tick(void)
{
    uint8_t m[SIZE + 16 + 5 * WORDS];
    uint32_t n = 0, i, kept;

    /* The main loop's USB service, while the start has not reached it. */
#ifdef LUMI_DIAG_USB_EARLY
    if (!late && ticks % 10u == 0)
        (void)lumi_usb_service(&lumi_state_usb, &lumi_state_usb_env);
#endif
    if (++ticks < 5000u)
        return;
    ticks = 0;
    if (count != reported) {
        reported = count;
        still = 0;
    } else if (++still == 2) {
        for (i = 0; i < WORDS; ++i)
            stuck[i] = *(volatile uint32_t *)where[i];
    }
    m[n++] = 0xF0;
    m[n++] = 0x7D;
    m[n++] = 0x44;
    n = put(m, n, count);
    m[n++] = last;
    m[n++] = (uint8_t)(still > 0x7Fu ? 0x7Fu : still);
    for (i = 0; i < WORDS; ++i)
        n = put(m, n, stuck[i]);
    kept = count < SIZE ? count : SIZE;
    for (i = 0; i < kept; ++i)
        m[n++] = marks[i];
    m[n++] = 0xF7;
    (void)lumi_queue_push_sysex(&lumi_state_usb.rings[1], m, (uint16_t)n);
}
#else
typedef int lumi_diag_unused;
#endif

#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_DROPS)
#include "lumi_application_state.h"
#include "lumi_queue.h"
#include "lumi_usb.h"

volatile uint32_t lumi_diag_drops[LUMI_DIAG_DROP_COUNT];

/* Once per USB service (1 ms): a report when a drop count has moved, at most
 * twice a second, and one every 30 s regardless. */
void lumi_diag_drops_report(void)
{
    static uint32_t sent[LUMI_DIAG_DROP_COUNT], since;
    uint8_t m[4 + 5 * LUMI_DIAG_DROP_COUNT];
    uint32_t now[LUMI_DIAG_DROP_COUNT], n = 0, i, j, moved = 0;

    if (++since < 500u)
        return;
    for (i = 0; i < LUMI_DIAG_DROP_COUNT; ++i)
        now[i] = lumi_diag_drops[i];
    for (i = LUMI_DIAG_USB_INACTIVE; i <= LUMI_DIAG_REWIND; ++i)
        moved |= now[i] ^ sent[i];
    if (moved == 0 && since < 30000u)
        return;
    m[n++] = 0xF0;
    m[n++] = 0x7D;
    m[n++] = 0x45;
    for (i = 0; i < LUMI_DIAG_DROP_COUNT; ++i)
        for (j = 0; j < 5; ++j)
            m[n++] = (uint8_t)((now[i] >> (7 * j)) & 0x7Fu);
    m[n++] = 0xF7;
    if (lumi_queue_push_sysex(&lumi_state_usb.rings[1], m, (uint16_t)n)) {
        since = 0;
        for (i = 0; i < LUMI_DIAG_DROP_COUNT; ++i)
            sent[i] = now[i];
    }
}
#endif

#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_SCHED)
#include "lumi_application_state.h"
#include "lumi_queue.h"
#include "lumi_usb.h"

#define SYST_CVR (*(volatile uint32_t *)0xE000E018u)
#define COUNTS 2250u /* SysTick's counts a tick: its reload + 1 (lumi_boot_late) */
#define NONE 0xFFu
#define D lumi_diag_sched

lumi_diag_sched_state lumi_diag_sched = {.running = NONE};

/* The tick is counted at the handler's end, after SysTick has started the next: a tick counted
 * between the two reads means both are read again. */
__attribute__((noinline)) uint32_t lumi_diag_sched_now(void)
{
    uint32_t tick = lumi_state_sched.tick, count = SYST_CVR;

    if (lumi_state_sched.tick != tick) {
        tick = lumi_state_sched.tick;
        count = SYST_CVR;
    }
    return tick * COUNTS + (COUNTS - 1u - count);
}

/* A period that ends with the mark still set is lost: in the task's own run (T9: the mark is
 * cleared after the run), or with the task waiting for its turn. A mark's time is its tick's
 * start, so what a run waits includes the handler's own lateness. */
void lumi_diag_sched_mark(unsigned int task, uint32_t now)
{
    D.marked[task] = D.marked[task] + 1;
    if (!lumi_state_sched.pending[task])
        D.mark_time[task] = now;
    else if (D.running == task)
        D.lost_run[task] = D.lost_run[task] + 1;
    else
        D.lost_wait[task] = D.lost_wait[task] + 1;
}

__attribute__((noinline)) uint32_t lumi_diag_sched_begin(unsigned int task)
{
    static const uint16_t limit[LUMI_DIAG_SCHED_BINS - 1] = {COUNTS / 2, COUNTS, 5 * COUNTS, 10 * COUNTS};
    uint32_t start = lumi_diag_sched_now(), delay = start - D.mark_time[task], bin = 0;

    while (bin < LUMI_DIAG_SCHED_BINS - 1 && delay >= limit[bin])
        ++bin;
    ++D.delay_bin[task][bin];
    D.delay_sum[task] += delay;
    if (delay > D.delay_max[task])
        D.delay_max[task] = delay;
    D.running = (uint8_t)task;
    return start;
}

/* run_min holds the least run + 1: 0 is none since the last report. */
__attribute__((noinline)) void lumi_diag_sched_end(unsigned int task, uint32_t start)
{
    uint32_t run;

    D.running = NONE;
    run = lumi_diag_sched_now() - start;
    ++D.runs[task];
    D.run_sum[task] += run;
    if (D.run_min[task] - 1u >= run)
        D.run_min[task] = run + 1;
    if (run > D.run_max[task])
        D.run_max[task] = run;
}

/* T10: the wait entered with a mark set, to the main loop's next instruction (the interrupt
 * that ends the wait runs first). */
__attribute__((noinline)) void lumi_diag_sched_wait(void)
{
    uint32_t start = lumi_diag_sched_now(), wait;

    __asm__ volatile("wfi");
    wait = lumi_diag_sched_now() - start;
    ++D.waits_marked;
    D.wait_sum += wait;
    if (wait > D.wait_max)
        D.wait_max = wait;
}

void lumi_diag_sched_vm(uint32_t start)
{
    uint32_t run = lumi_diag_sched_now() - start;

    ++D.vm_runs;
    D.vm_sum += run;
    if (run > D.vm_max)
        D.vm_max = run;
}

/* F0 7D 46, the kind, 32-bit words as five 7-bit bytes low first, F7. Kind 0: the time, the
 * 10 kHz tick, the ms tick, the cycle counter, task 3's runs and its phase A calls, the waits
 * (all, with a mark set, their time's sum and greatest), the VM part (runs, budget stops, time's
 * sum and greatest), frames published and taken, the key task's calls by backlog. Kind 1 to 8,
 * that task: the time, periods ended, lost in its run, lost waiting, runs, run time's sum, least
 * + 1 and greatest, the wait from mark to run's sum and greatest, and its five bins. The least
 * and the greatest are since the kind's last report; the rest count from the start and wrap. */
void lumi_diag_sched_report(void)
{
    static uint32_t since, kind, started;
    uint32_t w[21], words = 0, n = 0, i, j;
    uint8_t m[5 + 5 * 21];

    if (!started) {
        /* The cycle counter, for the share of the time the core is awake. */
        *(volatile uint32_t *)0xE000EDFCu |= 0x01000000u;
        *(volatile uint32_t *)0xE0001004u = 0;
        *(volatile uint32_t *)0xE0001000u |= 1u;
        started = 1;
    }
    if (++since < 100u)
        return;
    w[words++] = lumi_diag_sched_now();
    if (kind == 0) {
        w[words++] = lumi_state_sched.tick;
        w[words++] = lumi_state_service.tick;
        w[words++] = *(volatile uint32_t *)0xE0001004u;
        w[words++] = D.runs[3];
        w[words++] = D.phase_a;
        w[words++] = D.waits;
        w[words++] = D.waits_marked;
        w[words++] = D.wait_sum;
        w[words++] = D.wait_max;
        w[words++] = D.vm_runs;
        w[words++] = D.vm_stops;
        w[words++] = D.vm_sum;
        w[words++] = D.vm_max;
        w[words++] = D.frames;
        w[words++] = D.iterations;
        for (i = 0; i < 4; ++i)
            w[words++] = D.backlog[i];
    } else {
        w[words++] = D.marked[kind];
        w[words++] = D.lost_run[kind];
        w[words++] = D.lost_wait[kind];
        w[words++] = D.runs[kind];
        w[words++] = D.run_sum[kind];
        w[words++] = D.run_min[kind];
        w[words++] = D.run_max[kind];
        w[words++] = D.delay_sum[kind];
        w[words++] = D.delay_max[kind];
        for (i = 0; i < LUMI_DIAG_SCHED_BINS; ++i)
            w[words++] = D.delay_bin[kind][i];
    }
    m[n++] = 0xF0;
    m[n++] = 0x7D;
    m[n++] = 0x46;
    m[n++] = (uint8_t)kind;
    for (i = 0; i < words; ++i)
        for (j = 0; j < 5; ++j)
            m[n++] = (uint8_t)((w[i] >> (7 * j)) & 0x7Fu);
    m[n++] = 0xF7;
    if (!lumi_queue_push_sysex(&lumi_state_usb.rings[1], m, (uint16_t)n))
        return; /* no room: at the next call */
    since = 0;
    if (kind == 0) {
        D.wait_max = D.vm_max = 0;
    } else {
        D.run_min[kind] = D.run_max[kind] = D.delay_max[kind] = 0;
    }
    kind = kind == LUMI_SCHED_BOOT_TASKS - 1 ? 0 : kind + 1;
}
#endif

#if defined(LUMI_DEVICE) && defined(LUMI_DIAG_RAW)
#include "lumi_application_state.h"
#include "lumi_queue.h"
#include "lumi_usb.h"

#define TIM5 0x40000C00u
#define REG(address) (*(volatile uint32_t *)(address))
#define FIFO 15360u  /* bytes waiting for the host: what stock's stack room leaves */
#define HISTORY 8u   /* frames kept a key, for what came before a strike */
#define RECORD 12u   /* a key's frame */
#define BATCH 32u    /* frames a time record */
#define PART 56u     /* record bytes a message */
/* A record's first byte: a key's frame has the key in bits 0 to 4 (0 to 23), the key's state
 * after the frame in bits 5 and 6, and bit 7 set when the keys took no new frame; the others: */
enum { TIMES = 24, STRIKE, LIFT, STATUS, SURVEY };

volatile uint32_t lumi_diag_raw_stamp[LUMI_SCAN_RING];
static uint8_t fifo[FIFO];
static uint32_t head, used; /* where the next byte goes, and the bytes waiting */
static uint32_t frames, refused, repeats, most;
static uint8_t history[LUMI_SENSOR_KEYS][HISTORY][RECORD];
static uint32_t sent[LUMI_SENSOR_KEYS]; /* the last frame of the key's put at full rate */
static uint16_t cool[LUMI_SENSOR_KEYS];
static uint8_t hot[LUMI_SENSOR_KEYS], state[LUMI_SENSOR_KEYS];
static uint8_t times[9 + 2 * (BATCH - 1)];
static uint32_t timed, stamped;
static const lumi_sensor_frame *raw;

/* A whole record or nothing. */
static int push(const uint8_t *record, uint32_t n)
{
    uint32_t i;

    if (FIFO - used < n) {
        ++refused;
        return 0;
    }
    for (i = 0; i < n; ++i) {
        fifo[head] = record[i];
        head = head + 1 == FIFO ? 0 : head + 1;
    }
    used += n;
    if (used > most)
        most = used;
    return 1;
}

static uint8_t *word(uint8_t *at, uint32_t value)
{
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
    return at + 4;
}

static uint8_t *real(uint8_t *at, float value)
{
    uint32_t bits;

    __builtin_memcpy(&bits, &value, 4);
    return word(at, bits);
}

/* Two conversions in three bytes. */
static uint8_t *pair(uint8_t *at, uint32_t a, uint32_t b)
{
    at[0] = (uint8_t)a;
    at[1] = (uint8_t)((a >> 8 & 0xFu) | b << 4);
    at[2] = (uint8_t)(b >> 4);
    return at + 3;
}

static void warm(unsigned int key, uint8_t count)
{
    if (hot[key] < count)
        hot[key] = count;
}

/* STRIKE: the key, the frame's low 16 bits, the velocity, note and channel, 0; then as floats the
 * slope, the attack's first and last filtered values, the key's running least and greatest slope
 * after this strike, and the mapped velocity. */
static void strike(unsigned int index, const lumi_key_state *key, uint32_t frame)
{
    uint8_t r[32], *at = r;

    *at++ = STRIKE;
    *at++ = (uint8_t)index;
    *at++ = (uint8_t)frame;
    *at++ = (uint8_t)(frame >> 8);
    *at++ = key->velocity;
    *at++ = key->note;
    *at++ = key->channel;
    *at++ = 0;
    at = real(at, key->velocity_diagnostic.slope);
    at = real(at, key->first);
    at = real(at, key->last);
    at = real(at, key->curve.minimum);
    at = real(at, key->curve.maximum);
    at = real(at, key->velocity_diagnostic.mapped);
    (void)push(r, sizeof r);
}

/* LIFT: the key, the frame's low 16 bits; then as floats the release baseline, the pressure
 * signal and the pressure calibration, after the release. */
static void lift(unsigned int index, const lumi_key_state *key, uint32_t frame)
{
    uint8_t r[16], *at = r;

    *at++ = LIFT;
    *at++ = (uint8_t)index;
    *at++ = (uint8_t)frame;
    *at++ = (uint8_t)(frame >> 8);
    at = real(at, key->release_baseline);
    at = real(at, key->pressure_signal);
    at = real(at, key->pressure_calibration);
    (void)push(r, sizeof r);
}

/* TIMES: the first frame and its TIM5 count, then each later frame's count less the one before
 * as 16 bits, 0xFFFF for more; BATCH frames. */
static void timing(uint32_t frame, uint32_t stamp)
{
    uint32_t delta = stamp - stamped;

    if (timed == 0) {
        times[0] = TIMES;
        (void)word(word(times + 1, frame), stamp);
    } else {
        if (delta > 0xFFFFu)
            delta = 0xFFFFu;
        times[7 + 2 * timed] = (uint8_t)delta;
        times[8 + 2 * timed] = (uint8_t)(delta >> 8);
    }
    stamped = stamp;
    if (++timed == BATCH) {
        timed = 0;
        (void)push(times, sizeof times);
    }
}

/* STATUS: the frame, TIM5's count and the 10 kHz tick now, the records refused for want of room,
 * the frames the keys took no new frame for, the most bytes that have waited; as floats the
 * three references; the 48 start-up conversions, two in three bytes. */
static void status(uint32_t frame)
{
    uint8_t r[1 + 6 * 4 + 3 * 4 + 3 * LUMI_SENSOR_SAMPLES / 2], *at = r;
    unsigned int i;

    *at++ = STATUS;
    at = word(at, frame);
    at = word(at, REG(TIM5 + 0x24u));
    at = word(at, lumi_state_sched.tick);
    at = word(at, refused);
    at = word(at, repeats);
    at = word(at, most);
    for (i = 0; i < 3; ++i)
        at = real(at, lumi_state_consumer.reference[i]);
    for (i = 0; i < LUMI_SENSOR_SAMPLES; i += 2)
        at = pair(at, lumi_state_scan.reference[i], lumi_state_scan.reference[i + 1]);
    (void)push(r, sizeof r);
}

/* SURVEY: the frame, then its 144 conversions, phase by phase, two in three bytes. */
static void survey(uint32_t frame)
{
    uint8_t r[5 + 3 * LUMI_SENSOR_PHASES * LUMI_SENSOR_SAMPLES / 2], *at = r;
    unsigned int phase, i;

    *at++ = SURVEY;
    at = word(at, frame);
    for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase)
        for (i = 0; i < LUMI_SENSOR_SAMPLES; i += 2)
            at = pair(at, raw->sample[phase][i], raw->sample[phase][i + 1]);
    (void)push(r, sizeof r);
}

/* The slot is read after the keys have used it; the scan writes it again three frames on. */
void lumi_diag_raw_frame(int slot)
{
    static uint8_t started;
    uint32_t frame, stamp = stamped, i;
    unsigned int k, phase;
    uint8_t repeat = 0;

    if (!started) {
        REG(0x40023840u) |= 8u; /* RCC APB1ENR: TIM5, as stock's start has it */
        REG(TIM5 + 0x28u) = 8;  /* PSC */
        REG(TIM5 + 0x14u) = 1;  /* EGR: UG loads it */
        REG(TIM5 + 0x00u) = 1;  /* CR1: CEN */
        started = 1;
    }
    if (slot >= 0) {
        raw = &lumi_state_scan.ring[slot];
        stamp = lumi_diag_raw_stamp[slot];
    } else {
        ++repeats;
        repeat = 0x80u;
    }
    if (raw == 0)
        return;
    frame = ++frames;
    timing(frame, stamp);
    if ((frame & 1023u) == 0)
        warm((frame >> 10) % LUMI_SENSOR_KEYS, 56);
    for (k = 0; k < LUMI_SENSOR_KEYS; ++k) {
        const lumi_key_state *key = &lumi_state_keys.key[k];
        uint8_t *r = history[k][frame % HISTORY], *at = r + 3, now = key->state, was = state[k];

        r[0] = (uint8_t)(k | (uint32_t)now << 5 | repeat);
        r[1] = (uint8_t)frame;
        r[2] = (uint8_t)(frame >> 8);
        for (phase = 0; phase < LUMI_SENSOR_PHASES; ++phase)
            at = pair(at, raw->sample[phase][2 * k], raw->sample[phase][2 * k + 1]);
        state[k] = now;
        if (was == LUMI_KEYS_IDLE && now != LUMI_KEYS_IDLE)
            warm(k, 32);
        if (was == LUMI_KEYS_ATTACK && now == LUMI_KEYS_HELD)
            strike(k, key, frame);
        if (now == LUMI_KEYS_HELD && key->quiet_count == 1)
            warm(k, 8);
        if (was != LUMI_KEYS_IDLE && now == LUMI_KEYS_IDLE) {
            if (was == LUMI_KEYS_ATTACK) {
                warm(k, 8);
            } else {
                lift(k, key, frame);
                warm(k, 8);
                cool[k] = 512;
            }
        }
        if (hot[k] != 0) {
            for (i = HISTORY; i-- > 0;) {
                if (i >= frame || frame - i <= sent[k])
                    continue;
                if (!push(history[k][(frame - i) % HISTORY], RECORD))
                    break;
                sent[k] = frame - i;
            }
            --hot[k];
        } else if ((now >= LUMI_KEYS_HELD && key->quiet_count != 0 && (frame & 3u) == 0) ||
                   (now != LUMI_KEYS_IDLE && (frame & 31u) == 0) || (cool[k] != 0 && (frame & 15u) == 0)) {
            (void)push(r, RECORD);
        }
        if (cool[k] != 0)
            --cool[k];
    }
    if ((frame & 511u) == 256u)
        survey(frame);
    if ((frame & 1023u) == 512u)
        status(frame);
}

/* F0 7D 47, the message's count (7 bits), then up to PART record bytes: for every seven, their
 * top bits in one byte (the first's lowest), then their low seven bits; F7. Only while the USB
 * ring holds a packet or less, so that the keyboard's own messages wait 3 ms at most behind
 * these. */
void lumi_diag_raw_report(void)
{
    static uint8_t sequence;
    uint8_t m[5 + PART + PART / 7];
    uint32_t n = used, tail = (head + FIFO - used) % FIFO, count = 0, i, j, top;

    if (n == 0 || lumi_queue_used(&lumi_state_usb.rings[1]) > 60u)
        return;
    if (n > PART)
        n = PART;
    m[count++] = 0xF0;
    m[count++] = 0x7D;
    m[count++] = 0x47;
    m[count++] = sequence;
    for (i = 0; i < n; i += 7) {
        top = 0;
        for (j = 0; j < 7 && i + j < n; ++j)
            top |= (uint32_t)(fifo[(tail + i + j) % FIFO] >> 7) << j;
        m[count++] = (uint8_t)top;
        for (j = 0; j < 7 && i + j < n; ++j)
            m[count++] = fifo[(tail + i + j) % FIFO] & 0x7Fu;
    }
    m[count++] = 0xF7;
    if (!lumi_queue_push_sysex(&lumi_state_usb.rings[1], m, (uint16_t)count))
        return;
    used -= n;
    sequence = (uint8_t)((sequence + 1) & 0x7Fu);
}
#endif
