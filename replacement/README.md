# The firmware source

C source of the application for the main processor (an STM32F446) of the LUMI
Keys BLOCK and the Piano M. It reproduces ROLI's application 1.3.9 module by
module, its defects included, and fixes those defects behind switches. It
contains no ROLI firmware, decompiled code, vendor HAL or binary blobs.

Comments name the addresses of the ROLI routines and tables each piece
reproduces, and some point to research notes that are not published.

## Layout

- `src/`, `include/`: the modules: key scanning and velocity (`lumi_sensor`,
  `lumi_keys`, `lumi_stock_velocity`), MIDI out and in (`lumi_midi_out`,
  `lumi_midi_in`), chords and scales (`lumi_chord`), the settings and their
  store (`lumi_config`, `lumi_store`), the link to the Bluetooth chip
  (`lumi_link`, `lumi_nordic`), USB (`lumi_usb`), lights (`lumi_leds`,
  `lumi_lighting`), joined keyboards (`lumi_topology`), the LittleFoot VM
  (`lumi_vm_*`), the scheduler and start-up (`lumi_sched`, `lumi_boot`,
  `lumi_startup`), and the application that wires them up (`lumi_application*`).
  c2.2.0-inofficial builds no VM: `lumi_custom` is our script in C, and
  `lumi_native` runs it where the VM ran programs.
- `tests/`: host unit tests, one `test_lumi_*.c` per module and one
  `test_fix_*.c` per group of fixes.
- `tools/`: the image build (`build_application.py`) and the test runners.
- `littlefoot/`: the two scripts: `CustomRoliPianoM.cubic.littlefoot` (the
  original, with the velocity curve in the script and no curve page; the
  script loader offers it for stock behaviour) and
  `CustomRoliPianoM.littlefoot` (v2's, with the velocity curve page; the
  source of `src/lumi_custom.c`, which c2.2.0-inofficial runs in its place).
- `m1/`: an early minimal application (clocks, the link's heartbeat, the
  version reply), kept as a build and link check; not part of the firmware
  and never run on a keyboard.
- `lumi_application.ld`: the link script for the application slot at
  `0x08020000`.

## Switches

`include/lumi_fix.h` has one switch per fix. A switch is 1 in the device image
and in a build with `LUMI_FIXES`, 0 elsewhere, so the host tests can compare
ROLI's exact behaviour and the fixed one. `-DLUMI_STOCK_EXACT` turns every
switch off; a single switch is set on the command line (`-DLUMI_FIX_K1=0`).
Fixes marked `LUMI_FIX_HELD` are written and tested but not in the released
images.

c1.4.0-inofficial is the device image with the velocity switches V6, V7 and V8
off (and so V11, V13 and V14, which need them). c2.2.0-inofficial has them
on, and `LUMI_FIX_NATIVE`: no LittleFoot VM, our script's behaviour in C.
V14 is the velocity curve page's curve: the firmware bends V13's velocity
through the mark page 4 stores in config 76. `LUMI_FIX_NATIVE` is off by
default; with it, `LUMI_NATIVE_FRAME_RATE` (the expression every scan frame)
and `LUMI_NATIVE_SCRIPT_FIXES` (the script's own bugs) are on unless set to
0, which gives the script exactly as the VM runs it.

## Build

`tools/build_application.py` compiles every `src/*.c` (but the test-only
oracles it lists) at `-Oz` with clang, links with `zig ld.lld` and checks the
image: the vector table against ROLI's, the slot size, the stack room and the
data layout. Files only: nothing is packaged or sent.

```sh
CLANG=/path/to/clang python3 replacement/tools/build_application.py --output build-dir \
    --builtin-image roli-application.bin [--program replacement/littlefoot/CustomRoliPianoM.bin]
```

`--builtin-image` is ROLI's application image; the build takes ROLI's built-in
LittleFoot program from it into the build directory only. `--program` builds
in another program instead: a compiled `.bin`, or a LittleFoot source when
`LITTLEFOOT_COMPILE` names a compiler. `LUMI_EXTRA_FLAGS` adds compiler flags,
such as switches; with `-DLUMI_FIX_NATIVE=1` the image has no program and
`--program` is refused. `scripts/build_release.py` builds both released
packages this way from ROLI's update file.

## Tests

```sh
python3 replacement/tools/test_host.py                  # every host test, plain -O2
python3 replacement/tools/test_host.py --sanitize       # again under ASan and UBSan
python3 replacement/tools/test_host.py --arm-object     # also compile the modules for Cortex-M4
```

```sh
python3 replacement/tools/test_startup.py
python3 replacement/tools/test_tasks.py --output build-dir/tasks
python3 replacement/tools/test_live.py --output build-dir/live
```

These run the start-up code, the scheduler's tasks and the modules' wiring in
the Unicorn emulator (`pip install unicorn`) at a synthetic address.
`tools/build_m1.py` and `tools/build_key_engine.py` build `m1/` and the key
engine as a Cortex-M4F library, as link checks.
