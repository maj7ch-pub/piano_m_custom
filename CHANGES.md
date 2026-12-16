# What changes compared with ROLI's firmware 1.3.9

There are two firmwares, one for each behaviour. Both replace only the
keyboard's main application; the Bluetooth chip's firmware and the
bootloaders stay as they are.

- **c1.4.0-inofficial**, [stock behaviour](STOCK.md): 1.3.9 with its bugs
  fixed. Velocity works as in 1.3.9 (apart from one fix for very hard
  strikes), and ROLI's built-in program is kept.
- **c2.2.0-inofficial**, [new behaviour](NEW.md): c1.4.0's fixes, plus new
  velocity and release handling, and the settings of our LittleFoot script
  built into the firmware, a velocity curve among them, in place of the
  LittleFoot runtime. It replaces c2.0.0 and c2.1.0-inofficial, which ran
  our script on the runtime.

Neither is made or supported by ROLI. Settings are stored in the same format
as in 1.3.9, so a keyboard can go back to ROLI's firmware and forward again.

## c1.4.0-inofficial: fixes to 1.3.9

c2.2.0-inofficial has these fixes too. It runs no LittleFoot program, so of
those under LittleFoot programs only one concerns it: notes ended with
velocity 0 by a joined keyboard.

### Notes and chords

- **More keys held than MIDI channels** (MPE or a channel range): 1.3.9 put
  the new note on a channel still playing another, so both shared its pitch
  bend and pressure. Now the older note gets a note-off first; its key, still
  held, stays silent. Modes with every key on one channel are unchanged.
- **Chord and scale modes**: with some scales, or after a transpose change
  while keys were down, a note-off could end a different note than the one
  that started, leaving a stuck note. Now each note-off ends the note that
  sounds. A note-off the chord tracking had lost now still ends its note.
- **Chord or scale settings out of range** read unrelated memory. Now an
  unknown chord plays the single note, and an unknown scale (19 and up) plays
  and lights as chromatic.
- **Keys sharing a channel**: when another key takes over the channel's pitch
  bend, its bend is now sent at once (1.3.9 waited until it changed). When the
  key sending channel pressure is released, the remaining key's pressure is
  now sent (1.3.9 kept the released key's value).
- **Channel pressure in single-channel mode**, when a program leaves note
  handling to the firmware: 1.3.9 sent the highest pressure of all keys, released
  ones included, every frame, so it stuck at the last value. Now it follows the
  sounding notes, is sent only when it changes, and returns to 0.
- **Polyphonic pressure**: after 24 different note/channel pairs, 1.3.9 stopped
  filtering out repeated values. Now it keeps filtering.
- **Very hard strikes**: a computed velocity above 255 came out as velocity 1.
  Now it is 127. (Found in the code; not seen on a keyboard.)
- **Switching key handling with a key down**: releasing that key sent a stray
  pressure message and a note-off for note 127. Now nothing extra is sent.

### Joining keyboards

- Two joined keyboards could take from seconds to minutes to settle on their
  octaves; until then a key played right and wrong notes, two octaves apart.
  This happened with programs that share the octave position between
  keyboards, not with ROLI's built-in program on both. Now each keyboard keeps
  its own octave position. A keyboard on its own is unchanged.

### MIDI from the computer

- **Notes ended with note-on velocity 0** (common in computer programs) left
  their keys lit, and the keyboard never dimmed when idle. Now the keys go
  dark when the notes end.
- **Busy MIDI input** could overwrite MIDI still waiting in the USB buffer,
  garbling or losing it. Now data that does not fit is dropped cleanly, and a
  USB packet whose length is not a multiple of four bytes no longer shifts the
  packets after it.
- **Song Position Pointer** was read as quarter notes instead of sixteenths.
  The tempo taken from incoming MIDI clock now rounds to the nearest value.
- **A velocity above 127** (not valid MIDI) lit its key in a random colour.
  Now the light treats it as 127.

### USB

- One malformed request (a descriptor request with an oversized length) could
  stop the keyboard. Now it can't.
- An unsupported request is now refused at once, as the USB standard requires;
  1.3.9 left the computer waiting for seconds. Status, configuration and
  interface queries now get an answer instead of an empty reply.
- A rare timing window in which a USB connection could fail is closed (not
  seen in practice), and a second address assignment without a bus reset no
  longer gives the keyboard a mixed-up address.

### Settings storage and power cuts

- **Factory reset** removed only every other stored item. Now it removes every
  stored setting and the stored program.
- **Tidying a full store** could lose settings, and a power cut during it
  could lose more. Now nothing is lost: each entry is copied and checked
  before the original is deleted.
- **Saving into a full store** could delete the old value and write nothing.
  Now the old value stays. A power cut while a storage area was being
  prepared could later lose live settings; now they survive.
- Smaller faults: after a damaged entry was removed at start-up, the next
  setting loaded only on the following start; an entry ending exactly at the
  end of the store lost its data; after 32 failed reads nothing could be
  opened until a restart. All fixed.

### LittleFoot programs

- **Glides** from `sendPitchBend` took half the time given, and a time not a
  multiple of 32 ms stopped short of the target. Now they take the full time
  and reach the target.
- **Notes ended with note-on velocity 0** by a program or a joined keyboard:
  after 16 of them, every further note to the computer was dropped. Now it
  works.
- **SysEx sent in parts**: a channel message sent while the SysEx was open was
  swallowed into it, garbling both. Now both go out whole. A SysEx longer than
  127 bytes jammed SysEx output for good; now it is dropped.
- **Malformed `sendMIDI` messages** (missing data bytes, starting with a data
  byte, a lone F0) went out with leftover or wrong bytes. Now they are not
  sent.
- **The lowest key's pressure** was never visible to programs. Now it is.
- **The internal clock** ran slightly slow (119.05 bpm when set to 120). Now
  it keeps the set tempo on average. The keyboard sends no MIDI clock; only
  programs using clock events, such as arpeggiators, notice this.
- **Memory safety**: a faulty program, or a faulty upload from the computer,
  can no longer read or write outside the program's memory; it stops with an
  error instead.
- **ROLI's built-in program with incoming notes**: releasing one particular key
  wrote past one of the firmware's tables. Running the firmware on a computer,
  we saw this change thousands of the messages sent afterwards; we have not
  seen it on a keyboard. It no longer happens.

### Lights

- **Octave change with scale lights on**: some lit black keys (E♭, A♭ and B♭
  in C minor, for example) flickered and stayed bright during the slide while
  the others went dark. Now they all fade out and back in.
- **Long uptime**: after 49.7 days of running, the keys could go black for
  days. Fixed.

### Robustness

No difference in normal use; malformed input no longer crashes or confuses
the keyboard.

- Malformed messages from the computer, a joined keyboard or the Bluetooth
  chip stay inside their buffers. A setting sent out of range is limited to
  its range.
- Damaged data in the settings store can no longer crash the keyboard or hang
  it at start-up.
- An empty SysEx, an out-of-range channel number, and out-of-range button, USB
  endpoint and sensor values are now checked; some of these crashed 1.3.9.
- The link to the Bluetooth chip no longer re-reads old data after a short
  transfer or overruns its input buffer.
- Needless work in every key scan is gone: each scan frame takes 27 to 55 µs
  less.

## c2.2.0-inofficial: new behaviour

The fixes above (of those for LittleFoot programs, only the one for notes
ended with velocity 0), plus the following.

### Playing and velocity

- **One velocity range for all keys.** In 1.3.9 each key learned its own range
  from its strikes since power-on. After a few minutes, the same strike could
  give 127 on one key and 65 on another, and a key struck hard once played
  quieter until the next restart. Now every key uses the same fixed range.
- **Velocity from the strike's greatest force.** 1.3.9 used how fast the force
  rose about 5 ms after contact, which shifted with the scan timing, so the
  same strike could come out several steps louder or softer. Now it is the
  greatest force the key reads during the strike.
- **Notes keep sounding while a key is held down lightly.** In 1.3.9 a note
  ended once the reading fell to the level that starts a note, and a lightly
  held key reads at or below that level. Notes cut off while held, and a key
  bouncing back up could play again at velocity 1. Now a note starts at the
  same level but sounds until the key is almost fully released.
- **A fixed velocity curve in the firmware**, one for the white keys and one
  for the black keys (a black key's shorter lever puts less force on its
  sensor). The softest strike gives 1, the loudest 127, and the curve follows
  a cubic shape in between.
- **The lowest and highest keys** use the white keys' curve. In 1.3.9 they sent
  velocity 1 for the softest sixth of their strikes.
- **Low velocity sensitivity settings** could make a black key struck at its
  hardest give velocity 1 (in 1.3.9 at settings up to 40, in c1.4.0 up to 22).
  That is gone. The curve is tuned for sensitivity 48, which the firmware
  sets; another value bends it louder or softer, as in 1.3.9, within 1 to 127.
- **Your own velocity curve.** Page 4 of the settings chooses which strike
  comes out as velocity 64, from 5 to 121. The firmware bends every strike's
  velocity through that point, from 0 to 127, smoothly and always rising: a
  higher point makes playing softer, a lower one louder. As the firmware
  comes, the point is 64 and every velocity passes unchanged. If the keyboard
  is set to send one fixed velocity for every strike, that velocity is not
  bent.

### Settings on the keyboard, built in

- **No LittleFoot runtime.** The firmware runs no LittleFoot program: not
  ROLI's built-in one, and not one loaded from ROLI's apps or from our script
  loader. What our LittleFoot script did is now part of the firmware, written
  in C: the settings on the keyboard, the lights, the four modes and their
  MIDI.
- **The same settings as our script**, on the same pages, plus page 4, the
  velocity curve; see the [manual](docs/manual/). They are stored where the
  script stored them, so settings made with the script stay.
- **Smoother aftertouch and pitch bend.** The script moved each held key's
  pressure and pitch bend towards the key's reading 50 times a second. The
  firmware moves them with every scan of the keys, about a thousand times a
  second, and sends a value only when it changes: up to 90 times a second
  with one key held, less often the more keys are held, never less often
  than the script. They also start moving 20 ms sooner after a strike. The
  smoothing settings, pages 7 and 10, keep their meaning.
