# New and improved behaviour

Firmware **c2.2.0-inofficial**: the fixes of c1.4.0-inofficial, a new
velocity response, and our settings built into the firmware. You change the
brightness, the velocity range and curve, pressure, pitch bend and each
mode's MIDI on the keyboard itself, without a computer and without loading
anything.

- Download
  [`piano-m-custom-c2.2.0-inofficial.syx`](https://maj7.ch/piano-m-custom/packages/piano-m-custom-c2.2.0-inofficial.syx)
  and install it with the [installer](web/installer/).
- The **[manual](docs/manual/)** shows the settings, page by page.
- [CHANGES.md](CHANGES.md#c220-inofficial-new-behaviour) lists every change.

## What is new

- **Velocity.** One range for all keys, taken from the strike's greatest
  force, where 1.3.9 let each key learn its own. Notes keep sounding while a
  key is held down lightly.
- **Your own velocity curve.** Settings page 4 chooses which strike comes
  out as velocity 64: softer or louder playing, always rising.
- **Settings on the keyboard, built in.** The pages of our LittleFoot
  script are now part of the firmware: there is no script to load. Settings
  made with the script stay.
- **Smoother aftertouch and pitch bend.** They follow the keys with every
  scan, about a thousand times a second, where the script did so 50 times a
  second, and go out whenever they change: up to 90 times a second with one
  key held. They also start sooner after a strike.

## No LittleFoot scripts

c2.2.0-inofficial runs no LittleFoot program: not ROLI's built-in one, not
one loaded from ROLI's apps, and not our script, which is for
[stock behaviour](STOCK.md). For a script of your own, use stock behaviour.

c2.2.0 replaces c2.0.0 and c2.1.0-inofficial, which ran our script on the
LittleFoot runtime. Install it over either.
