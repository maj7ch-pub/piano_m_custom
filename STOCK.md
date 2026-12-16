# Stock behaviour

The keyboard plays as ROLI made it, with the bugs we found fixed: firmware
**c1.4.0-inofficial**, ROLI's 1.3.9 rebuilt from this source. Velocity works
as in 1.3.9, apart from one fix for very hard strikes, and ROLI's built-in
program runs as before.

- Download
  [`piano-m-custom-c1.4.0-inofficial.syx`](https://maj7.ch/piano-m-custom/packages/piano-m-custom-c1.4.0-inofficial.syx)
  and install it with the [installer](web/installer/).
- [CHANGES.md](CHANGES.md#c140-inofficial-fixes-to-139) lists every fix.

## Our LittleFoot script

The keyboard runs a small program, a LittleFoot script, that turns your
playing into MIDI and lights its keys. Ours runs in place of ROLI's built-in
one and lets you set, on the keyboard itself, without a computer: the
brightness, the velocity range, the pressure range and its smoothing, the
pitch-bend range and its smoothing, and each mode's pitch bend and
aftertouch.

- **[Script loader](web/installer/script/)**: loads the script over USB, in
  Chrome or Edge, and stores it on the keyboard. It takes a few seconds.
- **[Script manual](docs/script-manual/)**: the settings, page by page.
- It runs on c1.4.0-inofficial and on ROLI's own 1.3.9. The script loader
  asks the keyboard for its version first and loads nothing on other
  firmware.
- To remove it, so that ROLI's built-in program runs again: hold Octave −
  and Octave +, then press Mode. This factory reset also returns every
  setting to its default.
- It does not run on c2.2.0-inofficial, which has these settings built in,
  with a velocity curve page and smoother aftertouch and pitch bend: see
  [new behaviour](NEW.md).
- Its velocity curve is fixed: between the ends you set, it makes soft and
  middle strikes louder.
- Its source:
  [CustomRoliPianoM.cubic.littlefoot](replacement/littlefoot/CustomRoliPianoM.cubic.littlefoot).
