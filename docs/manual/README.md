# Settings on the keyboard: the manual

Firmware c2.2.0-inofficial lets you change how a Piano M or LUMI Keys BLOCK
plays on the keyboard itself, without a computer. The settings are built into
the firmware: there is no script to load.

They are the settings of our LittleFoot script, plus page 4, the velocity
curve. The script itself is for stock behaviour, on c1.4.0-inofficial; its
own [script manual](../script-manual/) has the same pages but page 4. Both
store the settings in the same place, so the ones made with the script stay
when you install c2.2.0.

In the pictures the keys are numbered 1 to 24 from the left, and the three
buttons are drawn as a column: Mode, Octave − and Octave +. A dashed outline
means blinking; hatching means no light. The colours are the ones the
firmware asks for; on the keyboard they look somewhat different.
[All pictures on one page](img/overview.png).

## Playing

![Play mode](img/play-mode.svg)

- The white keys glow warm white, the black keys stay dark. A key you hold
  lights up, and fades back about a second after you let go.
- **Mode** steps through the four modes: 1, 2, 3, 4, then 1 again.
- **Octave −** and **Octave +** move the keyboard one octave down or up,
  from −4 to +5. At either end that button goes dark.
- Both octave buttons show what the current mode sends, as slowly fading
  colours (below). For a few seconds after switching on or pressing Mode they
  fade four times as fast.

![A key held](img/play-key-held.svg)

![What the octave buttons show](img/octave-buttons.svg)

## Opening the settings

Hold **Octave −** and press **Octave +** (or the other way round). The keys
light up as the first settings page, and the two octave buttons take turns
blinking, Octave − yellow and Octave + blue. The octave you play in stays as
it was: the second button press moves it back.

![Opening the settings](img/enter-settings.svg)

In the settings:

- **Octave +** goes to the next page. After page 11 comes page 1 again.
- **Octave −** leaves the settings, on any page.
- **A key** sets the page's value. It takes effect at once.
- **Mode** steps the mode, as when playing.

The settings open on the page you left them on; after switching on, on
page 1.

## The pages

| Page | Setting | Colour | Key 1 to key 24 | Default |
|---|---|---|---|---|
| 1 | Brightness | white | 0 to 100 | 100 (key 24) |
| 2 | Velocity, lower end: what the softest strike sends | magenta | 0 to 126 | 1 (key 1) |
| 3 | Velocity, upper end: what the hardest strike sends | magenta | 1 to 127 | 127 (key 24) |
| 4 | Velocity curve: the strike that sends 64 | magenta | 5 to 121 | 64, a straight line (key 13) |
| 5 | Pressure, lower end: less pressure sends no aftertouch | cyan | 0 to 126 | 1 (key 1) |
| 6 | Pressure, upper end: this much pressure sends full aftertouch | cyan | 1 to 127 | 127 (key 24) |
| 7 | Pressure smoothing | cyan | 1 (none) to 24 | 10 (key 10) |
| 8 | Pitch bend, lower end: a smaller movement bends nothing | yellow | 1 to 8191 | 0 |
| 9 | Pitch bend, upper end: this much movement bends fully | yellow | 1 to 8192 | 8192 (key 24) |
| 10 | Pitch-bend smoothing | yellow | 1 (none) to 24 | 10 (key 10) |
| 11 | Each mode's pitch bend and aftertouch | | | |

The keys in between give values in between, in even steps.

### Pages 1 to 3, 5, 6, 8 and 9: a value or a range

On page 1 the keys up to the current brightness are lit, and the key of the
current value blinks.

![Page 1: brightness](img/page-1.svg)

On the range pages, the keys from the lower to the upper end are lit, and the
page's own end blinks. A key struck sets that end. Struck past the other end,
the two ends swap; they always stay at least 1 apart.

![Page 2: velocity, lower end](img/page-2.svg)

![Page 3: velocity, upper end](img/page-3.svg)

For example, key 5 on page 2 and key 21 on page 3 give velocities from 22 to
110:

![Page 2 after striking key 5](img/page-2-key-5.svg)

![Page 3 after striking key 21](img/page-3-key-21.svg)

![Page 5: pressure, lower end](img/page-5.svg)

![Page 6: pressure, upper end](img/page-6.svg)

![Page 8: pitch bend, lower end](img/page-8.svg)

![Page 9: pitch bend, upper end](img/page-9.svg)

### Page 4: the velocity curve

This page bends the velocity of every strike, before pages 2 and 3 fit it
into their range. Each key stands for a velocity a strike can give, from 0
at key 1 to 127 at key 24, 5 or 6 apart; key 13, middle C, is 64. Each key
is lit as brightly as the velocity that comes out for it, from off to full
magenta, so the curve shows as the brightness rising along the keys.

The blinking key is the mark: a strike at its velocity comes out as 64.
Strike a key to move the mark there. The curve keeps 0 at 0 and 127 at 127
and rises smoothly through the mark, so a harder strike never comes out
softer.

- **Key 13**, middle C: a straight line, every velocity as it is. The
  firmware comes this way.
- **A key right of middle C**: strikes come out softer, most in the middle.
  Key 16 makes a strike of 81 send 64, and one of 40 send 27.
- **A key left of middle C**: strikes come out louder. Key 10 makes a
  strike of 48 send 64, and one of 20 send 31.
- **Key 1 or key 24** sets the mark of key 2 or key 23, the furthest it
  goes.

![Page 4: velocity curve](img/page-4.svg)

![Page 4 after striking key 16](img/page-4-key-16.svg)

If the keyboard is set to send one fixed velocity for every strike (a setting
of the firmware's, not on these pages), the curve does nothing.

### Pages 7 and 10: smoothing

The key of the current value blinks, and light runs along the keys below it,
more slowly for a higher value. Key 1 means no smoothing: aftertouch or pitch
bend follows your hand at once. Higher keys make it follow more slowly and
smoothly.

The firmware moves each held key's aftertouch and pitch bend with every scan
of the keys, about a thousand times a second, where the script did so 50
times a second. It sends a value whenever it changes: up to 90 times a
second with one key held, less often the more keys are held, never less
often than the script. Both also start sooner after a strike. A smoothing
setting takes as long to follow your hand as it did with the script.

![Page 7: pressure smoothing](img/page-7.svg)

![Page 10: pitch-bend smoothing](img/page-10.svg)

### Page 11: each mode's pitch bend and aftertouch

Each of the four modes has three keys: keys 1–3 for mode 1, 8–10 for mode 2,
15–17 for mode 3 and 22–24 for mode 4. The keys between the groups do nothing.

- **The first key, pitch bend**, steps with each strike: MPE (per-note pitch
  bend, yellow), off (dim green), channel pitch bend (orange), MPE again.
- **The middle key** makes that mode the current one; the current mode's key
  blinks.
- **The third key, aftertouch**, steps with each strike: poly aftertouch
  (light cyan), off (dim blue-grey), channel aftertouch (indigo), poly again.

![Page 11: each mode](img/page-11.svg)

As they come, mode 1 sends MPE with poly aftertouch, mode 2 poly aftertouch
without pitch bend, mode 3 neither, and mode 4 MPE without aftertouch.

## Leaving the settings

Press **Octave −** on any page. The keyboard plays again with the new
settings; leaving undoes nothing.

![Leaving the settings](img/leave-settings.svg)

## Switching off

The settings stay when you switch the keyboard off, with two exceptions:

- The choice between channel and poly aftertouch (page 11) is not kept: after
  switching on, every mode with aftertouch is back on poly aftertouch.
  Aftertouch off is kept.
- A lower end of 0 on page 2 or page 5 comes back as 1.

The keyboard also switches itself off. On a USB cable it stays on only while
an app on the computer has its MIDI open: with no such app, it switches off
about a minute after you switch it on, or about a minute after the last app
lets go. The cable alone does not keep it on; a Bluetooth MIDI connection
does. This is ROLI's original behaviour; neither of our firmwares changes it.

## Things to know

- **Brightness 0 turns every light off**, the settings pages too. Key 1 on
  page 1 does it. You are still on page 1: strike a key further right to
  bring the lights back.
- **At octave +5, keys 21 to 24 play the wrong notes**: the lowest notes
  of MIDI (0 to 3) instead of notes above the top of the MIDI range. Pressing
  Octave + at +5, or Octave − at −4, also moves the keys one octave further
  for up to a second before they come back.
