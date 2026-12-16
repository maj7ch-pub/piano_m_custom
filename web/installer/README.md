# ROLI Piano M web installer

A page that installs a firmware package on a Piano M or a LUMI Keys BLOCK
(the same keyboard under its former name) from Chrome or Edge, over USB
through Web MIDI with SysEx, or over Bluetooth through Web Bluetooth, and
loads a LittleFoot script over USB. It is plain HTML and JavaScript with no
build step and no server side.

## Installing a package

1. Identity Request: a ROLI device, family 2, member 6 (LUMI Keys), or nothing
   is sent. Over Bluetooth only, no reply at all lets the user choose to send
   anyway: a keyboard whose main processor does not run may not answer.
2. The package, one message at a time, each waiting for its acknowledgement
   (2 s; 10 s for the header and the final message). Any timeout or nonzero
   status aborts, and then the restart command is not sent.
3. The restart command, then a watch for the keyboard's return: the USB port
   for 60 s, or a Bluetooth reconnection for 90 s. A keyboard back within
   5 s (USB) or 10 s (Bluetooth) skipped the copy: the same image was
   installed already.
4. Identity Request again; the reported version is compared with the
   package's version line.

The page accepts only packages that stage the main processor's application
alone (`protocol.js`, `decodePackage`, as `scripts/firmware_codec.py` reads
them), for header `I:lightkey`, and refuses a version line the keyboard would
read as 1.1.4 or older, or with a number above 127. It sends nothing before
Check or Install, and only to the port or keyboard chosen.

## Loading a script

Step 4 loads a LittleFoot script and saves it on the keyboard, as
`scripts/littlefoot_upload.py PLAN --save --send` does (`littlefoot.js` is a
port of it): identity, the topology (exactly one keyboard, else nothing is
loaded), endAPIMode and beginAPIMode, the keyboard's packet counter, the
program's packets two at a time, each pair acknowledged (resent after 250 ms,
at most 9 tries), pings every 400 ms, saveProgramAsDefault, 1 s of pings,
endAPIMode. Any surprise before the save sends endAPIMode, on which the
keyboard goes back to the program it has stored. Over USB only.

The two programs are packet plans the LittleFoot compiler wrote, in
`programs/`: `v2.packets.txt` from
`replacement/littlefoot/CustomRoliPianoM.littlefoot` (built into
c2.1.0-inofficial, with the velocity curve page) and `cubic.packets.txt` from
`CustomRoliPianoM.cubic.littlefoot` (for c1.4.0-inofficial and ROLI's 1.3.9).

## Bluetooth

- Packets of 20 bytes: Web Bluetooth does not tell a page the link's packet
  size, and 20 bytes fit every link.
- The chooser shows devices with the Bluetooth MIDI service; the identity
  check refuses anything but a LUMI Keys.
- The link drops when the keyboard restarts; the page reconnects (10 s an
  attempt, 90 s in all), subscribes again and asks for identity.
- A link dropped after the final acknowledgement, before the restart
  command, is not an error: the keyboard may restart by itself then.

A keyboard connected over Bluetooth to anything else (Audio MIDI Setup,
ROLI's apps, a phone or tablet) does not advertise, nor does a working
keyboard on a USB host after its first minute. Web Bluetooth is in Chrome and
Edge on macOS, Windows and ChromeOS, and in Chrome on Android; on Linux behind
a flag; not in Safari, Firefox or on iOS.

## Run it locally

```
python3 -m http.server 8000 --bind 127.0.0.1 --directory web/installer
```

Open `http://localhost:8000/` in Chrome. Browsers allow Web MIDI and Web
Bluetooth only on https:// or localhost pages. The page takes its look, and
maj7.ch's header and footer, from `https://maj7.ch/maj7.css` and
`https://maj7.ch/maj7.js`; without them it still works, unstyled. Its links
to the other pages and the packages work on the website only.

## Tests

`npm test` in this directory (Node 20 or later, and Python 3), files only:

- `test/protocol.test.mjs`: the package reader against
  `scripts/firmware_codec.py` on the packages in `release/` (or
  `LUMI_PACKAGES`), damaged and unsuitable packages, the Bluetooth framing
  and reader against `scripts/ble_midi.py`, the send loop on a fake link. The
  package tests skip until `scripts/build_release.py` has written `release/`;
  `ROLI_UPDATE_DIR`, a directory holding ROLI's update, adds the check that
  the page refuses it.
- `test/littlefoot.test.mjs`: the script upload's messages against
  `scripts/littlefoot_upload.py`'s dry run, for both programs; the upload on a
  fake keyboard: pings, a lost acknowledgement resent, and joined keyboards,
  no topology, a wrong acknowledgement and a silent keyboard each stopping
  with endAPIMode and no save.

Licence: MIT (`../../LICENSE`).
