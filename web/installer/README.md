# ROLI Piano M web installer

Two pages for a Piano M or a LUMI Keys BLOCK (the same keyboard under its
former name), in Chrome or Edge: `index.html` installs a firmware package,
over USB through Web MIDI with SysEx or over Bluetooth through Web Bluetooth;
`script/index.html`, the script loader, loads our LittleFoot script over USB.
They are plain HTML and JavaScript with no build step and no server side.
`midi.js` holds what both pages need over USB: MIDI access, the keyboard's
port and the identity check.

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

## Loading the script

The script loader loads the LittleFoot script and saves it on the keyboard,
as `scripts/littlefoot_upload.py PLAN --save --send` does (`littlefoot.js` is
a port of it): identity, the topology (exactly one keyboard, else nothing is
loaded), endAPIMode and beginAPIMode, the keyboard's packet counter, the
program's packets two at a time, each pair acknowledged (resent after 250 ms,
at most 9 tries), pings every 400 ms, saveProgramAsDefault, 1 s of pings,
endAPIMode. Any surprise before the save sends endAPIMode, on which the
keyboard goes back to the program it has stored. Over USB only.

The script is for stock behaviour. After the identity reply, the page loads
nothing unless the keyboard reports a version below 2.0.0: ROLI's 1.3.9 or
c1.4.0-inofficial (`littlefoot.js`, `scriptFirmware`). From 2.2.0
(c2.2.0-inofficial) the firmware runs no LittleFoot program; it has the
script's settings built in. 2.0.0 to 2.1.x, the withdrawn c2.0.0 and
c2.1.0-inofficial, shape the velocity themselves, so the script would not
play as on stock. A keyboard that does not answer the identity request gets
nothing at all.

The program is a packet plan the LittleFoot compiler wrote:
`programs/cubic.packets.txt`, from
`replacement/littlefoot/CustomRoliPianoM.cubic.littlefoot`.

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

Open `http://localhost:8000/`, or `http://localhost:8000/script/` for the
script loader, in Chrome. Browsers allow Web MIDI and Web Bluetooth only on
https:// or localhost pages. The pages take their look, and maj7.ch's header
and footer, from `https://maj7.ch/maj7.css` and `https://maj7.ch/maj7.js`;
without them they still work, unstyled. Their links to the other pages and
the packages work on the website only.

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
  `scripts/littlefoot_upload.py`'s dry run; the versions the script is loaded
  on; the upload on a fake keyboard: pings, a lost acknowledgement resent, and
  joined keyboards, no topology, a wrong acknowledgement and a silent keyboard
  each stopping with endAPIMode and no save.

Licence: MIT (`../../LICENSE`).
