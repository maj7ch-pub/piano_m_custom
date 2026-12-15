#ifndef LUMI_PACE_H
#define LUMI_PACE_H

/* Cycle pads: on the device (LUMI_DEVICE), code that must take stock's cycles
 * takes them through pads of no-ops; elsewhere the macros are empty.
 *
 * LUMI_PACE(id) is the pad lumi_pace_values.h's LUMI_PACE_ID_id makes, of V
 * cycles (scripts/m4_cycles.py's model) in one of two forms:
 * - LUMI_PACE_LINE_: K x 4 bytes, K <= V <= 2K - 1 (or both 0: no pad), V - K
 *   pairs of 16-bit no-ops, then 2K - V 32-bit ones, one 4-byte statement
 *   each; its last instruction is always 32-bit.
 * - LUMI_PACE_LOOP_: a count of N in a register the compiler chooses, a loop
 *   of a 16-bit no-op, a 32-bit decrement and a branch back to the no-op (4
 *   cycles a turn, 4N in all), then a line of 4 words (4 to 7 cycles): 7
 *   words and V = 4N + 4 to 4N + 7, for long pads.
 * So a pad's size, and the compiler's estimate of it, depend on its form but
 * not on its cycles. scripts/vm_timing.py measures them and writes
 * lumi_pace_values.h.
 *
 * LUMI_MARK(id): no code, a place the timing tools find.
 *
 * Each records its address and id in .lumi_pace, a section the image does
 * not load.
 */
#ifdef LUMI_DEVICE
#include <stdint.h>

#include "lumi_pace_values.h"

#define LUMI_PACE_NOTE_(kind, id, percent) \
    ".pushsection .lumi_pace,\"\"," percent "progbits\n\t.word 1b\n\t.asciz \"" kind #id "\"\n\t.popsection\n"
#define LUMI_PACE_LINE_(id, body) __asm__ volatile("1:\n" body LUMI_PACE_NOTE_("pace:", id, "%"))
#define LUMI_PACE_LOOP_(id, n, body)                                                          \
    do {                                                                                      \
        uint32_t lumi_pace_count_;                                                            \
        __asm__ volatile("1:\n\tmovw %0, #" #n "\n2:\n\t.inst.n 0x46c0\n\tsubs.w %0, %0, #1\n" \
                         "\tbne 2b\n" body LUMI_PACE_NOTE_("pace:", id, "%%")                  \
                         : "=&r"(lumi_pace_count_)                                            \
                         :                                                                    \
                         : "cc");                                                             \
    } while (0)
/* No production pads: the application must be at least as fast as stock, never padded to match it. */
#define LUMI_PACE(id) ((void)0)
#define LUMI_MARK(id) __asm__ volatile("1:\n\t" LUMI_PACE_NOTE_("mark:", id, "%"))
#else
#define LUMI_PACE(id) ((void)0)
#define LUMI_MARK(id) ((void)0)
#endif

#endif
