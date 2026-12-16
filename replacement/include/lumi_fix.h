/* Fixes of stock's bugs (owner, 2026-11-23), one switch per entry of docs/STOCK_QUIRKS.md.
 * docs/FIXES.md has the rules and what each fix does.
 *
 * A switch is 1 in the device image and in a build with LUMI_FIXES, 0 elsewhere: the host
 * suite and the differential harness keep comparing stock's exact behaviour. A device image
 * built with LUMI_STOCK_EXACT has every switch 0 and is the stock replica, byte for byte.
 * A single switch can be overridden on the command line (-DLUMI_FIX_K1=0).
 *
 * Use them as plain conditions, `if (LUMI_FIX_O1 && ...)`, so both sides are compiled. */
#ifndef LUMI_FIX_H
#define LUMI_FIX_H

#if defined(LUMI_FIXES) || (defined(LUMI_DEVICE) && !defined(LUMI_STOCK_EXACT))
#define LUMI_FIX 1
#else
#define LUMI_FIX 0
#endif

/* A fix that is written and tested but kept out of the device image: its behaviour is the
 * owner's to choose, or it was decided against (docs/FIXES.md). On in the fix tests only. */
#ifdef LUMI_FIXES
#define LUMI_FIX_HELD 1
#else
#define LUMI_FIX_HELD 0
#endif

/* Sensor, held keys, key handlers (KEY_L*), channel modes, chord router, MIDI output. */
#ifndef LUMI_FIX_V1
#define LUMI_FIX_V1 LUMI_FIX
#endif
#ifndef LUMI_FIX_V2
#define LUMI_FIX_V2 LUMI_FIX
#endif
#ifndef LUMI_FIX_V4
#define LUMI_FIX_V4 LUMI_FIX /* pass 0 no longer shapes the side signals for fields nothing reads */
#endif
/* The owner's choices from the raw-1 capture, 2026-11-30 (docs/fixes/v2-1.md). */
#ifndef LUMI_FIX_V6
#define LUMI_FIX_V6 LUMI_FIX /* one fixed velocity range for every key, no running least and greatest */
#endif
#ifndef LUMI_FIX_V7
#define LUMI_FIX_V7 LUMI_FIX /* velocity from the attack's greatest force, both readings of each frame */
#endif
#ifndef LUMI_FIX_V8
#define LUMI_FIX_V8 LUMI_FIX /* a sounding note holds while its key's phase 2 reads above 10, not 50 */
#endif
/* The decoder's phase-2 reading that V7 and V8 read is there only in a build that uses it. */
#define LUMI_FIX_V7_V8_STATE (LUMI_FIX_V7 || LUMI_FIX_V8)
/* The owner's velocity curve, 2026-12-01 (docs/fixes/v2-2.md). */
#ifndef LUMI_FIX_V11 /* off with V6 or V7 off, so that their builds stay as they were */
#define LUMI_FIX_V11 (LUMI_FIX && LUMI_FIX_V6 && LUMI_FIX_V7) /* velocity from two fixed curves of V7's force */
#endif
#if LUMI_FIX_V11 && !(LUMI_FIX_V6 && LUMI_FIX_V7)
#error "LUMI_FIX_V11 maps V7's force and keeps V6's range for the hold-off"
#endif
/* The owner's second calibration, 2026-12-01 (docs/fixes/v2-3.md): the cubic a second time on V11.
 * Rejected by the owner the same day (docs/fixes/v2-4.md); off, kept to rebuild v2-3. */
#ifndef LUMI_FIX_V12
#define LUMI_FIX_V12 0 /* V11's curves: the cubic at 0/127, the black keys matched by level */
#endif
#if LUMI_FIX_V12 && !LUMI_FIX_V11
#error "LUMI_FIX_V12 replaces V11's tables"
#endif
/* The owner's end points, 2026-12-01 (docs/fixes/v2-4.md). */
#ifndef LUMI_FIX_V13 /* off with V11 off, and with V12 on */
#define LUMI_FIX_V13 (LUMI_FIX_V11 && !LUMI_FIX_V12) /* V11 with 1 and 127 at the owner's softest and loudest */
#endif
#if LUMI_FIX_V13 && (!LUMI_FIX_V11 || LUMI_FIX_V12)
#error "LUMI_FIX_V13 replaces V11's tables, and V12's"
#endif
/* The owner's velocity curve page, 2026-12-16 (docs/fixes/v2-5.md). The config field it adds is
 * there only in a build with it, so that the builds without it stay as they were. */
#ifndef LUMI_FIX_V14 /* off with V13 off */
#define LUMI_FIX_V14 LUMI_FIX_V13 /* V13's velocity bent by the program's curve: 0, config 76, 127 to 0, 64, 127 */
#endif
#if LUMI_FIX_V14 && !LUMI_FIX_V11
#error "LUMI_FIX_V14 bends V11's velocity"
#endif
/* c2.2.0 (owner, 2026-12-16; docs/fixes/v2-6.md): no LittleFoot VM; the owner's custom program,
 * replacement/littlefoot/CustomRoliPianoM.littlefoot, native in the firmware (src/lumi_native.c,
 * src/lumi_custom.c). Off by default, in the device image too, so that c1.4.0 and the stock
 * replica stay byte for byte: the c2.2.0 build passes -DLUMI_FIX_NATIVE=1. */
#ifndef LUMI_FIX_NATIVE
#define LUMI_FIX_NATIVE 0
#endif
#ifdef LUMI_STOCK_EXACT
#undef LUMI_FIX_NATIVE
#define LUMI_FIX_NATIVE 0
#endif
/* With LUMI_FIX_NATIVE: each held key's pressure and bend every frame, slewed by the time since
 * the last frame and sent when changed, thinned as more keys are held. Off: the program's own
 * cadence, one press and one move every 20 held frames, as under the VM. */
#ifndef LUMI_NATIVE_FRAME_RATE
#define LUMI_NATIVE_FRAME_RATE LUMI_FIX_NATIVE
#endif
/* With LUMI_FIX_NATIVE: the program's own bugs fixed (docs/fixes/v2-6.md). Off: the program as
 * the VM runs it. */
#ifndef LUMI_NATIVE_SCRIPT_FIXES
#define LUMI_NATIVE_SCRIPT_FIXES LUMI_FIX_NATIVE
#endif
#if (LUMI_NATIVE_FRAME_RATE || LUMI_NATIVE_SCRIPT_FIXES) && !LUMI_FIX_NATIVE
#error "LUMI_NATIVE_FRAME_RATE and LUMI_NATIVE_SCRIPT_FIXES are parts of LUMI_FIX_NATIVE"
#endif
#ifndef LUMI_FIX_D2
#define LUMI_FIX_D2 LUMI_FIX
#endif
#ifndef LUMI_FIX_H4
#define LUMI_FIX_H4 LUMI_FIX
#endif
#ifndef LUMI_FIX_H5
#define LUMI_FIX_H5 LUMI_FIX
#endif
#ifndef LUMI_FIX_H7
#define LUMI_FIX_H7 LUMI_FIX
#endif
#ifndef LUMI_FIX_KEY_L1
#define LUMI_FIX_KEY_L1 LUMI_FIX
#endif
#ifndef LUMI_FIX_KEY_L2
#define LUMI_FIX_KEY_L2 LUMI_FIX
#endif
#ifndef LUMI_FIX_KEY_L3
#define LUMI_FIX_KEY_L3 LUMI_FIX
#endif
#ifndef LUMI_FIX_M1
#define LUMI_FIX_M1 LUMI_FIX /* owner, 2026-11-26: a taken channel's notes end first */
#endif
#ifndef LUMI_FIX_M6
#define LUMI_FIX_M6 LUMI_FIX
#endif
#ifndef LUMI_FIX_C1
#define LUMI_FIX_C1 LUMI_FIX
#endif
#ifndef LUMI_FIX_C2
#define LUMI_FIX_C2 LUMI_FIX
#endif
#ifndef LUMI_FIX_C3
#define LUMI_FIX_C3 LUMI_FIX
#endif
#ifndef LUMI_FIX_C4
#define LUMI_FIX_C4 LUMI_FIX
#endif
#ifndef LUMI_FIX_C5
#define LUMI_FIX_C5 LUMI_FIX
#endif
#ifndef LUMI_FIX_O1
#define LUMI_FIX_O1 LUMI_FIX
#endif
#ifndef LUMI_FIX_O3
#define LUMI_FIX_O3 LUMI_FIX
#endif
#ifndef LUMI_FIX_O4
#define LUMI_FIX_O4 LUMI_FIX
#endif
#ifndef LUMI_FIX_O7
#define LUMI_FIX_O7 LUMI_FIX
#endif
#ifndef LUMI_FIX_O8
#define LUMI_FIX_O8 LUMI_FIX
#endif
#ifndef LUMI_FIX_O9
#define LUMI_FIX_O9 LUMI_FIX
#endif
#ifndef LUMI_FIX_O10
#define LUMI_FIX_O10 LUMI_FIX
#endif
#ifndef LUMI_FIX_KEYS_NUMERIC
#define LUMI_FIX_KEYS_NUMERIC LUMI_FIX_HELD /* won't do (owner, 2026-11-27): no input reaches it; on, 384 bytes and some frames up to 71 cycles slower */
#endif

/* MIDI input, topology, Nordic link, buttons, clock, config. */
#ifndef LUMI_FIX_I8
#define LUMI_FIX_I8 LUMI_FIX
#endif
#ifndef LUMI_FIX_I8_SOURCE
#define LUMI_FIX_I8_SOURCE LUMI_FIX_HELD /* won't do (owner, 2026-11-27): the factory's 4A comes over USB, its answer goes to USB only: this refuses it */
#endif
#ifndef LUMI_FIX_I10
#define LUMI_FIX_I10 LUMI_FIX
#endif
#ifndef LUMI_FIX_I14
#define LUMI_FIX_I14 LUMI_FIX
#endif
#ifndef LUMI_FIX_I15
#define LUMI_FIX_I15 LUMI_FIX
#endif
#ifndef LUMI_FIX_I16
#define LUMI_FIX_I16 LUMI_FIX
#endif
#ifndef LUMI_FIX_I17
#define LUMI_FIX_I17 LUMI_FIX
#endif
#ifndef LUMI_FIX_I18
#define LUMI_FIX_I18 LUMI_FIX
#endif
#ifndef LUMI_FIX_I22
#define LUMI_FIX_I22 LUMI_FIX
#endif
#ifndef LUMI_FIX_I31
#define LUMI_FIX_I31 LUMI_FIX
#endif
#ifndef LUMI_FIX_I34
#define LUMI_FIX_I34 LUMI_FIX_HELD /* won't do (owner, 2026-11-27): no gain a player sees; on, 4 bytes larger and a standing gate allowance */
#endif
#ifndef LUMI_FIX_N10
#define LUMI_FIX_N10 LUMI_FIX
#endif
#ifndef LUMI_FIX_N14
#define LUMI_FIX_N14 LUMI_FIX /* owner, 2026-11-26: on, though its refill makes the link's re-arm about 235 cycles later than stock's */
#endif
#ifndef LUMI_FIX_N15
#define LUMI_FIX_N15 LUMI_FIX
#endif
#ifndef LUMI_FIX_K1
#define LUMI_FIX_K1 LUMI_FIX /* owner, 2026-11-26: the tempo heard is the set one (120, not 119.05, at 120 bpm) */
#endif
#ifndef LUMI_FIX_K2
#define LUMI_FIX_K2 LUMI_FIX
#endif
#ifndef LUMI_FIX_K7
#define LUMI_FIX_K7 LUMI_FIX
#endif
#ifndef LUMI_FIX_P3
#define LUMI_FIX_P3 LUMI_FIX
#endif
#ifndef LUMI_FIX_P6
#define LUMI_FIX_P6 LUMI_FIX
#endif

/* LittleFoot VM, natives and host packets. */
#ifndef LUMI_FIX_F2
#define LUMI_FIX_F2 LUMI_FIX
#endif
#ifndef LUMI_FIX_F6
#define LUMI_FIX_F6 LUMI_FIX
#endif
#ifndef LUMI_FIX_F10
#define LUMI_FIX_F10 LUMI_FIX
#endif
#ifndef LUMI_FIX_F18
#define LUMI_FIX_F18 LUMI_FIX
#endif
#ifndef LUMI_FIX_F23
#define LUMI_FIX_F23 LUMI_FIX
#endif
#ifndef LUMI_FIX_F24
#define LUMI_FIX_F24 LUMI_FIX
#endif
#ifndef LUMI_FIX_F25
#define LUMI_FIX_F25 LUMI_FIX
#endif
#ifndef LUMI_FIX_F26
#define LUMI_FIX_F26 LUMI_FIX
#endif
#ifndef LUMI_FIX_F27
#define LUMI_FIX_F27 LUMI_FIX
#endif
#ifndef LUMI_FIX_F28
#define LUMI_FIX_F28 LUMI_FIX
#endif
#ifndef LUMI_FIX_F29
#define LUMI_FIX_F29 LUMI_FIX
#endif
#ifndef LUMI_FIX_F30
#define LUMI_FIX_F30 LUMI_FIX
#endif
#ifndef LUMI_FIX_F32
#define LUMI_FIX_F32 LUMI_FIX
#endif
#ifndef LUMI_FIX_F33
#define LUMI_FIX_F33 LUMI_FIX
#endif

/* Settings store. */
#ifndef LUMI_FIX_S1
#define LUMI_FIX_S1 LUMI_FIX
#endif
#ifndef LUMI_FIX_S2
#define LUMI_FIX_S2 LUMI_FIX
#endif
#ifndef LUMI_FIX_S6
#define LUMI_FIX_S6 LUMI_FIX
#endif
#ifndef LUMI_FIX_S7
#define LUMI_FIX_S7 LUMI_FIX
#endif
#ifndef LUMI_FIX_S8
#define LUMI_FIX_S8 LUMI_FIX
#endif
#ifndef LUMI_FIX_S9
#define LUMI_FIX_S9 LUMI_FIX
#endif
#ifndef LUMI_FIX_S11
#define LUMI_FIX_S11 LUMI_FIX
#endif
#ifndef LUMI_FIX_S12
#define LUMI_FIX_S12 LUMI_FIX
#endif
#ifndef LUMI_FIX_S13
#define LUMI_FIX_S13 LUMI_FIX
#endif
#ifndef LUMI_FIX_S16
#define LUMI_FIX_S16 LUMI_FIX
#endif
#ifndef LUMI_FIX_S17
#define LUMI_FIX_S17 LUMI_FIX
#endif

/* USB device, scheduler, scan and consumer, LED drivers and lighting (LED_L*), start-up. */
#ifndef LUMI_FIX_U4
#define LUMI_FIX_U4 LUMI_FIX
#endif
#ifndef LUMI_FIX_U7
#define LUMI_FIX_U7 LUMI_FIX /* with U21 and I1 */
#endif
#ifndef LUMI_FIX_U8
#define LUMI_FIX_U8 LUMI_FIX
#endif
#ifndef LUMI_FIX_U9
#define LUMI_FIX_U9 LUMI_FIX
#endif
#ifndef LUMI_FIX_U12
#define LUMI_FIX_U12 LUMI_FIX
#endif
#ifndef LUMI_FIX_U13
#define LUMI_FIX_U13 LUMI_FIX
#endif
#ifndef LUMI_FIX_U19
#define LUMI_FIX_U19 LUMI_FIX
#endif
#ifndef LUMI_FIX_B16
#define LUMI_FIX_B16 LUMI_FIX
#endif
#ifndef LUMI_FIX_T18
#define LUMI_FIX_T18 LUMI_FIX
#endif
/* The scheduler's three, held until the keyboard measurement (docs/fixes/sched-1.md). */
#ifndef LUMI_FIX_T9
#define LUMI_FIX_T9 LUMI_FIX_HELD /* won't do (owner, 2026-11-27): a period that ends in its task's run is run late: more runs of tasks 3, 5 and 7 */
#endif
#ifndef LUMI_FIX_T10
#define LUMI_FIX_T10 LUMI_FIX_HELD /* won't do (owner, 2026-11-27): no wait with a task marked: the core sleeps less */
#endif
#ifndef LUMI_FIX_T27
#define LUMI_FIX_T27 LUMI_FIX_HELD /* won't do (owner, 2026-11-27): the ms tick follows the periods: LittleFoot's time and the fades run faster than stock's */
#endif
/* T27's own state (the scheduler's count, the service's two fields) is there only in a build
 * that can use it: with the switch on, or the fix tests' build. */
#define LUMI_FIX_T27_STATE (LUMI_FIX_T27 || LUMI_FIX_HELD)
#ifndef LUMI_FIX_LED_L3
#define LUMI_FIX_LED_L3 LUMI_FIX_HELD /* won't do (owner, 2026-11-27): start-up's probe of the chips a board lacks takes its branch: two accesses each */
#endif
#ifndef LUMI_FIX_LED_L10
#define LUMI_FIX_LED_L10 LUMI_FIX
#endif
#ifndef LUMI_FIX_LED_L13
#define LUMI_FIX_LED_L13 LUMI_FIX
#endif
#ifndef LUMI_FIX_LED_L15
#define LUMI_FIX_LED_L15 LUMI_FIX
#endif
#ifndef LUMI_FIX_T29
#define LUMI_FIX_T29 LUMI_FIX
#endif

/* The join/octave bug (docs/fixes/j1.md): the topology octave, item 8, is a block's own. */
#ifndef LUMI_FIX_JOIN_OCTAVE
#define LUMI_FIX_JOIN_OCTAVE LUMI_FIX
#endif

/* The last resort (docs/fixes/r1.md). */
#ifndef LUMI_FIX_LAST_RESORT
#define LUMI_FIX_LAST_RESORT LUMI_FIX
#endif

#endif
