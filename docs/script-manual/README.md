# The LittleFoot script: the manual

Our LittleFoot script lets you change how a Piano M or LUMI Keys BLOCK plays
on the keyboard itself, without a computer. It is for stock behaviour: it
runs on firmware c1.4.0-inofficial and on ROLI's own 1.3.9. Load it with the
[script loader](../../web/installer/script/).

It does not run on c2.2.0-inofficial, which has these settings built in,
plus a velocity curve page: see its [manual](../manual/).

In the pictures the keys are numbered 1 to 24 from the left, and the three
buttons are drawn as a column: Mode, Octave − and Octave +. A dashed outline
means blinking; hatching means no light. The colours are the ones the script
asks for; on the keyboard they look somewhat different.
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

- **Octave +** goes to the next page. After page 10 comes page 1 again.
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
| 4 | Pressure, lower end: less pressure sends no aftertouch | cyan | 0 to 126 | 1 (key 1) |
| 5 | Pressure, upper end: this much pressure sends full aftertouch | cyan | 1 to 127 | 127 (key 24) |
| 6 | Pressure smoothing | cyan | 1 (none) to 24 | 10 (key 10) |
| 7 | Pitch bend, lower end: a smaller movement bends nothing | yellow | 1 to 8191 | 0 |
| 8 | Pitch bend, upper end: this much movement bends fully | yellow | 1 to 8192 | 8192 (key 24) |
| 9 | Pitch-bend smoothing | yellow | 1 (none) to 24 | 10 (key 10) |
| 10 | Each mode's pitch bend and aftertouch | | | |

The keys in between give values in between, in even steps.

### Pages 1 to 5, 7 and 8: a value or a range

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

Between the two ends the script bends the velocity by a fixed curve that
makes soft and middle strikes louder. With the ends at 1 and 127, a strike
the firmware reads as 32 sends 61, one of 64 sends 83, and one of 96
sends 96.

![Page 4: pressure, lower end](img/page-4.svg)

![Page 5: pressure, upper end](img/page-5.svg)

![Page 7: pitch bend, lower end](img/page-7.svg)

![Page 8: pitch bend, upper end](img/page-8.svg)

### Pages 6 and 9: smoothing

The key of the current value blinks, and light runs along the keys below it,
more slowly for a higher value. Key 1 means no smoothing: aftertouch or pitch
bend follows your hand at once. Higher keys make it follow more slowly and
smoothly.

![Page 6: pressure smoothing](img/page-6.svg)

![Page 9: pitch-bend smoothing](img/page-9.svg)

### Page 10: each mode's pitch bend and aftertouch

Each of the four modes has three keys: keys 1–3 for mode 1, 8–10 for mode 2,
15–17 for mode 3 and 22–24 for mode 4. The keys between the groups do nothing.

- **The first key, pitch bend**, steps with each strike: MPE (per-note pitch
  bend, yellow), off (dim green), channel pitch bend (orange), MPE again.
- **The middle key** makes that mode the current one; the current mode's key
  blinks.
- **The third key, aftertouch**, steps with each strike: poly aftertouch
  (light cyan), off (dim blue-grey), channel aftertouch (indigo), poly again.

![Page 10: each mode](img/page-10.svg)

As they come, mode 1 sends MPE with poly aftertouch, mode 2 poly aftertouch
without pitch bend, mode 3 neither, and mode 4 MPE without aftertouch.

## Leaving the settings

Press **Octave −** on any page. The keyboard plays again with the new
settings; leaving undoes nothing.

![Leaving the settings](img/leave-settings.svg)

## Switching off

The script and its settings stay when you switch the keyboard off, with two
exceptions:

- The choice between channel and poly aftertouch (page 10) is not kept: after
  switching on, every mode with aftertouch is back on poly aftertouch.
  Aftertouch off is kept.
- A lower end of 0 on page 2 or page 4 comes back as 1.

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
