"""Load a compiled LittleFoot program into a ROLI keyboard over USB MIDI, as ROLI's host does.

Without --send this is a dry run: it reads a packet plan as the LittleFoot
compiler's --packets option writes it (ROLI's own remote-heap diff; the two
published plans are in web/installer/programs/), writes every message of the
upload to a file and prints a summary; no MIDI library is loaded and nothing is
sent. --send transmits to the keyboard: device access. It loaded both plans on
the LUMI Keys BLOCK and the Piano M (2026-11-25, 2026-12-01).

The sequence (docs/LITTLEFOOT_TOOL.md gives the sources in ROLI's code):
  1. the Universal Identity Request; a ROLI device must answer (our check, not ROLI's)
  2. topology request (command 1, to device 0); the reply must list one block: its index
  3. endAPIMode then beginAPIMode (commands 2, 0) to that index
  4. the device's packet counter K: the last acknowledgement in the 150 ms after
     beginAPIMode (0: endAPIMode made the device load its stored program, which
     clears the counter, and the device acknowledges a changed counter 10 ms later)
  5. the shared-data-change packets, numbered from K+1 (10 bits), at most the
     plan's group (two packets) unacknowledged; a group not acknowledged within
     250 ms is sent again; a ping (command 3) every 400 ms throughout
  6. with --save: saveProgramAsDefault (command 5)
  7. pings for --hold seconds
  8. endAPIMode (command 2): the device stores a program marked by 6, and
     otherwise goes back to its stored program

Stops at the first surprise (an acknowledgement of a packet not sent, no
acknowledgement after --resends tries, no topology, more than one block). Up to
step 6 the abort sends endAPIMode, on which the device reloads the program it
has stored: the keyboard is as it was. Nothing the keyboard stores changes
before step 8 with --save.

  .venv/bin/python scripts/littlefoot_upload.py PLAN [--save] [--output FILE]
  .venv/bin/python scripts/littlefoot_upload.py PLAN --save --send --port NAME
"""
import argparse
import asyncio
import hashlib
from pathlib import Path
import time

HEADER = bytes([0xF0, 0x00, 0x21, 0x10, 0x77])
BEGIN_API, TOPOLOGY, END_API, PING, SAVE = 0, 1, 2, 3, 5
COUNTER = 0x3FF  # the packet counter's 10 bits
PING_PERIOD, RESEND_AFTER = 0.4, 0.25  # roli_BlockImplementation.cpp, roli_LittleFootRemoteHeap.h
SETTLE = 1.0
COUNTER_WAIT = 0.15  # ours: an acknowledgement from before endAPIMode may still arrive first


class UploadError(Exception):
    pass


def checksum(data):
    """calculatePacketChecksum (roli_BitPackingUtilities.h) over the bytes after the device byte."""
    total = len(data) & 0xFF
    for b in data:
        total = (total * 3 + b) & 0xFF
    return total & 0x7F


def pack(fields):
    """Fields (value, bits), low bit first, 7 bits a byte."""
    stream = [value >> k & 1 for value, n in fields for k in range(n)]
    stream += [0] * (-len(stream) % 7)
    return bytes(sum(stream[j + k] << k for k in range(7)) for j in range(0, len(stream), 7))


def packet(device, data):
    return HEADER + bytes([device]) + bytes(data) + bytes([checksum(data), 0xF7])


def command(device, c):
    """A device command message: type 1 (7 bits), the command (9 bits)."""
    return packet(device, pack([(1, 7), (c, 9)]))


def restamp(message, index, device):
    """A shared-data-change packet with another packet index (the 16 bits after the 7-bit type)
    and device byte; the checksum follows."""
    data = bytearray(message[6:-2])
    assert message[:5] == HEADER and message[-1] == 0xF7 and message[-2] == checksum(data) and data[0] == 2
    for bit in range(16):
        at = 7 + bit
        data[at // 7] = data[at // 7] & ~(1 << at % 7) | (index >> bit & 1) << at % 7
    return packet(device, data)


def read_plan(path):
    """The plan's groups: lists of (index, message), each list acknowledged as a whole."""
    groups, group = [], []
    for line in Path(path).read_text().splitlines():
        kind, index, *rest = line.split(None, 2)
        if kind == "send":
            group.append((int(index), bytes.fromhex(rest[0])))
        elif kind == "ack":
            assert group and group[-1][0] == int(index), line
            groups.append(group)
            group = []
        else:
            raise ValueError(line)
    assert groups and not group, "the plan does not end with an acknowledgement"
    return groups


def numbered(groups, counter, device):
    """The plan's groups numbered on from the device's counter, for the device."""
    first = groups[0][0][0]
    return [[((counter + 1 + index - first) & COUNTER, restamp(message, (counter + 1 + index - first) & COUNTER, device))
             for index, message in group] for group in groups]


def steps(groups, device=0, counter=0, save=False, hold=SETTLE):
    """The upload as (kind, value, note): "send" a message, "topology", "counter" and "ack" waits
    for the device (counter: for that many seconds), "hold" seconds of pings. The dry run
    writes this list; Session.run sends the same messages in the same order."""
    yield "send", command(0, TOPOLOGY), "topology request"
    yield "topology", None, "the device's topology: one block, its index"
    yield "send", command(device, END_API), "endAPIMode"
    yield "send", command(device, BEGIN_API), "beginAPIMode"
    yield "counter", COUNTER_WAIT, "the device's last acknowledgement in this time: its packet counter"
    for group in numbered(groups, counter, device):
        for index, message in group:
            yield "send", message, f"shared data change, packet {index}"
        yield "ack", [index for index, _ in group], f"acknowledgement of packet {group[-1][0]}"
    if save:
        yield "send", command(device, SAVE), "saveProgramAsDefault"
    yield "hold", hold, "pings"
    yield "send", command(device, END_API), "endAPIMode" + (": the device stores the program" if save else
                                                           ": the device goes back to its stored program")


def bits_of(data):
    return [b >> k & 1 for b in data for k in range(7)]


def decode(message):
    """A packet from the device: (index, acknowledged counters, topology indices or None). The
    messages are read in order as ROLI's HostPacketDecoder does, up to the first it cannot place."""
    if message[:5] != HEADER or len(message) < 9 or not message[5] & 0x40 or message[-2] != checksum(message[6:-2]):
        return None
    stream, at, acks, blocks = bits_of(message[6:-2]), 32, [], None

    def take(n):
        nonlocal at
        if at + n > len(stream):
            raise EOFError
        value = sum(stream[at + k] << k for k in range(n))
        at += n
        return value

    fixed = {0x05: 8, 0x10: 42, 0x11: 42, 0x12: 42, 0x13: 66, 0x14: 66, 0x15: 66, 0x20: 17, 0x21: 17, 0x28: 96}
    try:
        while len(stream) - at >= 7:
            kind = take(7)
            if kind == 0x02:
                acks.append(take(10))
            elif kind in (0x01, 0x04):
                take(8)
                devices, connections = take(7), take(8)
                blocks = blocks or []
                for _ in range(devices):
                    take(16 * 7)
                    blocks.append(take(7))
                    take(6)
                take(24 * connections)
            elif kind in (0x06, 0x07):
                take(7)
                take(7 * take(7))
            elif kind == 0x18:
                take({4: 104, 0: 40}.get(take(4), 0))
            elif kind in fixed:
                take(fixed[kind])
            else:
                break
    except EOFError:
        pass
    return message[5] & 0x3F, acks, blocks


class Session:
    """The upload on a link (send, receive(timeout) as scripts/send_usb_midi.UsbLink)."""

    def __init__(self, link, say=print, clock=time.monotonic, resends=8):
        self.link, self.say, self.clock, self.resends = link, say, clock, resends
        self.device, self.last_ping, self.acks, self.blocks = 0, None, [], None

    async def send(self, message):
        await self.link.send(message)

    async def listen(self, seconds):
        """Messages from the device for up to `seconds`, a ping when one is due (once API mode is asked for)."""
        deadline = self.clock() + seconds
        while True:
            if self.last_ping is not None and self.clock() - self.last_ping >= PING_PERIOD:
                self.last_ping = self.clock()
                await self.send(command(self.device, PING))
            left = deadline - self.clock()
            if left <= 0:
                return
            try:
                message = await self.link.receive(min(left, 0.02))
            except TimeoutError:
                continue
            decoded = decode(message)
            if decoded is not None:
                self.acks += decoded[1]
                if decoded[2] is not None:
                    self.blocks = decoded[2]

    async def until(self, done, seconds):
        deadline = self.clock() + seconds
        while not done():
            if self.clock() >= deadline:
                return False
            await self.listen(0.005)
        return True

    async def run(self, groups, save, hold):
        dirty = api = False
        try:
            for attempt in range(4):  # ROLI's four topology requests, a second apart
                await self.send(command(0, TOPOLOGY))
                api = True  # any command turns API mode on in the device
                if await self.until(lambda: self.blocks is not None, 1.0):
                    break
            else:
                raise UploadError("no topology from the device")
            if len(self.blocks) != 1:
                raise UploadError(f"the topology lists {len(self.blocks)} blocks {self.blocks}; one keyboard at a time, not joined")
            self.device = self.blocks[0]
            self.say(f"Topology: one block, index {self.device}.")
            self.acks = []
            await self.send(command(self.device, END_API))
            await self.send(command(self.device, BEGIN_API))
            self.last_ping = self.clock()
            await self.listen(COUNTER_WAIT)
            if not await self.until(lambda: self.acks, 3.0):  # else its next repeat, 1 s apart at most
                raise UploadError("no acknowledgement after beginAPIMode")
            counter = self.acks[-1]
            self.say(f"The device's packet counter is {counter}.")
            plan = numbered(groups, counter, self.device)
            total = sum(len(group) for group in plan)
            done, previous = 0, counter
            for group in plan:
                indices = [index for index, _ in group]
                self.acks = []
                for tries in range(1 + self.resends):
                    for _, message in group:
                        await self.send(message)
                    await self.until(lambda: indices[-1] in self.acks, RESEND_AFTER)
                    strange = [a for a in self.acks if a != previous and a not in indices]
                    if strange:
                        raise UploadError(f"the device acknowledged packet {strange[0]}, expected {indices[-1]}")
                    if indices[-1] in self.acks:
                        break
                else:
                    raise UploadError(f"packet {indices[-1]} not acknowledged after {1 + self.resends} tries")
                done, previous = done + len(group), indices[-1]
                self.say(f"\r{done}/{total} packets acknowledged", end="", flush=True)
            self.say("\nThe whole program is acknowledged; it starts now.")
            if save:
                dirty = True
                await self.send(command(self.device, SAVE))
            await self.listen(hold)
            await self.send(command(self.device, END_API))
            await asyncio.sleep(0.3)  # let the message leave before the port closes
            api = False
        finally:
            if api and not dirty:
                # the device reloads its stored program, as it does by itself 5 s after the last ping
                await self.send(command(self.device, END_API))
                await asyncio.sleep(0.3)
                self.say("\nendAPIMode sent: the keyboard goes back to the program it has stored.")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("plan", type=Path, nargs="?", help="the --packets file of littlefoot_compile")
    parser.add_argument("--save", action="store_true",
                        help="saveProgramAsDefault: the keyboard stores the program; without it the "
                             "program runs for --hold seconds and the stored one comes back")
    parser.add_argument("--hold", type=float, default=None, metavar="SECONDS",
                        help=f"keep API mode (pings) this long after the upload (default {SETTLE:g} with --save, 30 without)")
    parser.add_argument("--output", type=Path, help="dry run: the message file (default: the plan's name with .messages.txt)")
    parser.add_argument("--device-index", type=int, default=0, help="dry run: the block's topology index to assume")
    parser.add_argument("--counter", type=int, default=0, help="dry run: the device's packet counter to assume")
    parser.add_argument("--list", action="store_true", help="list MIDI port names; sends nothing")
    parser.add_argument("--port", help="exact name of the keyboard's MIDI input and output")
    parser.add_argument("--send", action="store_true", help="transmit: device access")
    parser.add_argument("--wait", type=float, default=0.0, metavar="SECONDS", help="with --send: wait this long for the port")
    parser.add_argument("--resends", type=int, default=8, help="with --send: tries after the first for one group")
    args = parser.parse_args()
    if args.list:
        import rtmidi

        print("Inputs: ", rtmidi.MidiIn().get_ports())
        print("Outputs:", rtmidi.MidiOut().get_ports())
        return
    if args.plan is None:
        parser.error("a plan is needed")
    groups = read_plan(args.plan)
    hold = args.hold if args.hold is not None else SETTLE if args.save else 30.0
    if not args.send:
        if not 0 <= args.device_index <= 63 or not 0 <= args.counter <= COUNTER:
            parser.error("--device-index is 0..63 and --counter 0..1023")
        listed = list(steps(groups, args.device_index, args.counter, args.save, hold))
        output = args.output or args.plan.with_suffix(".messages.txt")
        lines = [f"{kind} {value.hex(' ')}  # {note}" if kind == "send" else
                 f"{kind} {value:g}  # {note}" if kind in ("hold", "counter") else
                 f"{kind}  # {note}" for kind, value, note in listed]
        output.write_text("\n".join(lines) + "\n")
        sent = [value for kind, value, _ in listed if kind == "send"]
        data = [m for m in sent if m[6] == 2]
        print(f"Plan {args.plan}: {len(data)} shared-data-change packets in {len(groups)} acknowledged groups, "
              f"{sum(map(len, data))} bytes, the longest {max(map(len, data))}.")
        print(f"Assumed: device index {args.device_index}, packet counter {args.counter} "
              f"(packets {(args.counter + 1) & COUNTER} to {(args.counter + len(data)) & COUNTER}).")
        print(f"{len(sent)} messages without the pings, {sum(-(-len(m) // 3) for m in sent)} USB-MIDI events, "
              f"sha256 {hashlib.sha256(b''.join(sent)).hexdigest()}.")
        print("Save: " + ("saveProgramAsDefault, then endAPIMode: the keyboard stores the program." if args.save else
                          f"no; the program runs for {hold:g} s, then the stored one comes back."))
        print(f"Messages written to {output}.")
        print("Dry run only; nothing was sent.")
        return
    if not args.port:
        parser.error("--send needs --port")
    from ble_midi import query_identity
    from send_usb_midi import ROLI, open_port

    link = open_port(args.port, args.wait)

    async def go():
        reply = await query_identity(link)
        if reply is None:
            raise UploadError("no identity reply; nothing else was sent")
        if reply["manufacturer"] != ROLI:
            raise UploadError("identity reply %s is not a ROLI device; nothing else was sent" % reply["raw"])
        print("Identity: family 0x%(family)04x, member 0x%(member)04x, highest version %(version)s." % reply)
        await Session(link, resends=args.resends).run(groups, args.save, hold)

    started = time.monotonic()
    try:
        asyncio.run(go())
    except UploadError as error:
        raise SystemExit(f"\nAborted: {error}.")
    print(f"Done in {time.monotonic() - started:.1f} s. " +
          ("endAPIMode sent after saveProgramAsDefault: the keyboard stores the program." if args.save else
           "endAPIMode sent without a save: the keyboard goes back to its stored program."))


if __name__ == "__main__":
    main()
