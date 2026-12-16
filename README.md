# ROLI Piano M firmware, inofficial

Open-source firmware for the main processor of ROLI's **Piano M**, formerly
called the **LUMI Keys BLOCK**: the part that reads the keys, lights them and
speaks MIDI. It is a rewrite in C of ROLI's firmware 1.3.9, with its bugs
fixed; v2 adds a new velocity response and a script whose settings, your own
velocity curve among them, you change on the keyboard itself.

Not made, supported or endorsed by ROLI. Piano M, LUMI Keys and BLOCKS are
ROLI's names. Installing firmware can go wrong; you do so at your own risk.

## The two firmwares

| Package | What it is |
|---|---|
| [`lumi-app-only-c1.4.0-inofficial.syx`](https://maj7.ch/piano-m-custom/packages/lumi-app-only-c1.4.0-inofficial.syx) | **Fixed stock.** ROLI's 1.3.9, rebuilt from this source with the bugs we found fixed, and ROLI's own built-in script. |
| [`lumi-app-only-c2.1.0-inofficial.syx`](https://maj7.ch/piano-m-custom/packages/lumi-app-only-c2.1.0-inofficial.syx) | **v2.** The same fixes, plus a new velocity response and our script built in, with settings on the keyboard, a velocity curve among them (see the [manual](docs/manual/)). It replaces c2.0.0-inofficial. |

Download a package by its name. The packages are on the website only; the
repository holds the source.
[CHANGES.md](CHANGES.md) lists what each changes from ROLI's 1.3.9.

Both packages replace only the application of the keyboard's main processor.
The Bluetooth chip's firmware and the bootloaders stay ROLI's and are left
alone, so the keyboard can take a new package over Bluetooth even when the
application does not start (below). Both were developed and tested on one
LUMI Keys BLOCK and one Piano M. The c2.1.0-inofficial package itself has
not yet been installed on a keyboard; they ran a measuring build of the
same firmware.

## Install

Open the installer page, **<https://maj7.ch/piano-m-custom/web/installer/>**, in Chrome or
Edge on macOS, Windows or ChromeOS, or in Chrome on Android. Safari, Firefox,
iPhone and iPad cannot install: they have no Web MIDI or no Web Bluetooth.

1. Choose the package you downloaded.
2. Connect: a USB cable, or Bluetooth.
3. Install. The transfer takes about half a minute; then the keyboard
   restarts and copies the new firmware for about 15 to 20 seconds, with only
   its power light on. Do not switch it off or unplug it meanwhile.

The page lists what to do first (quit ROLI's apps, one keyboard at a time) and
what to do if something goes wrong. It sends nothing to the keyboard until you
press Check or Install, and it accepts only packages that replace the main
processor's application of a LUMI Keys.

## The script and its settings

The keyboard runs a small program, a LittleFoot script, that turns your
playing into MIDI and lights its keys. With our script you set the brightness,
the velocity range and curve, the pressure range, pitch bend and each mode's
MIDI on the keyboard itself, without a computer: the **[manual](docs/manual/)** shows
how. The settings stay when the keyboard is switched off, with two
exceptions the manual lists.

v2 has the script built in. A script saved on the keyboard earlier, from
ROLI's apps or from the installer page, runs instead of the built-in one.
Step 4 of the installer page loads and saves one of ours, over USB:

- the **v2 script**, for c2.1.0-inofficial: the firmware shapes the velocity
  and bends it by the curve you set, and the script maps it onto your
  velocity range in a straight line;
- the **original script**, for c1.4.0-inofficial and ROLI's 1.3.9: the same
  settings but the velocity curve page, with a fixed curve in the script.

Both sources are in [replacement/littlefoot/](replacement/littlefoot/).

## If the keyboard does not start

The keyboard's Bluetooth chip keeps working when the firmware on its main
processor does not. The installer page installs a package over Bluetooth
then; it explains the steps under "If USB stopped working after an install".

To go back to ROLI's own firmware you need ROLI's package for the main
processor alone. This project cannot distribute ROLI's firmware. With ROLI's
update file (below), this makes it:

    python3 scripts/build_stm32_package.py "BLOCKS lightkey 1.3.9.syx" stock-app-only-1.3.9.syx

and the installer page installs it like ours.

## Build from source

You need Python 3, LLVM's clang, zig (for `ld.lld` and `objcopy`), and
ROLI's LUMI Keys 1.3.9 update, `BLOCKS lightkey 1.3.9.syx` (SHA-256
`7f621804adabcd82628ef418df54039854e33c4a8cefc0212c88d54e791e91ca`). It is
ROLI's and not part of this repository; ROLI's apps download it (in
`firmwareUpdate.zip`) when they update a keyboard.

    CLANG=/path/to/clang python3 scripts/build_release.py "BLOCKS lightkey 1.3.9.syx" --output release

The update supplies ROLI's application, against which the build checks its
own start-up, the packages' header lines and, for c1.4.0-inofficial, ROLI's
built-in script. c2.1.0-inofficial also needs our script compiled,
`replacement/littlefoot/CustomRoliPianoM.bin`, which this repository does not
hold: it has the source only. Built with clang 20.1.7 and zig 0.16.0, the
packages come out byte for byte as published; the script says whether yours
do.

[replacement/](replacement/) describes the source, its switches and its tests.
[web/installer/README.md](web/installer/README.md) describes the page and its tests.

## Licence

MIT ([LICENSE](LICENSE)). ROLI's built-in script inside the c1.4.0-inofficial
package stays ROLI's. The chord and scale tables in
`replacement/src/lumi_chord.c` equal ROLI's.
