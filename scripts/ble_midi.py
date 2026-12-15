"""Bluetooth MIDI framing and update protocol for lightkey Nordic firmware 1.3.9.

This module never accesses hardware. Packets follow the device decoder at
0x00029d04, which is stricter than the BLE MIDI specification: the timestamp
before F7 must equal the one before F0, and must share a Bluetooth packet with
the F7. Replies are read as the device encoder 0x00031ec0 writes them.
"""
import asyncio
import time

from firmware_codec import PREFIX, decode, split_messages


# Standard BLE MIDI UUIDs; both occur in the Nordic application image.
MIDI_SERVICE = "03b80e5a-ede8-4b33-a751-6ce34ec4c700"
MIDI_CHARACTERISTIC = "7772e5db-3868-4112-a1a9-f2669d106bf3"
# The device decoder indexes a packet with an 8-bit counter.
MAX_PACKET = 255
ACK_PREFIX = PREFIX + b"\x02"
IDENTITY_REQUEST = bytes.fromhex("f0 7e 7f 06 01 f7")
STATUS_BITS = {0x01: "low battery", 0x08: "offset mismatch",
               0x20: "packet checksum, header or final CRC failure"}


class UpdateError(Exception):
    pass


def stamp_now():
    """13-bit millisecond BLE MIDI timestamp."""
    return int(time.monotonic() * 1000) & 0x1fff


def ble_packets(message, stamp, max_payload):
    """Split one SysEx message into BLE MIDI packets of at most max_payload bytes."""
    if not 4 <= max_payload <= MAX_PACKET:
        raise ValueError("packet size must be 4..%d bytes" % MAX_PACKET)
    if (len(message) < 2 or message[0] != 0xf0 or message[-1] != 0xf7
            or any(byte > 127 for byte in message[1:-1])):
        raise ValueError("not a SysEx message")
    header = 0x80 | ((stamp >> 7) & 0x3f)
    stamp_byte = 0x80 | (stamp & 0x7f)
    packets = []
    packet = bytearray([header, stamp_byte, 0xf0])
    for byte in message[1:-1]:
        if len(packet) == max_payload:
            packets.append(bytes(packet))
            packet = bytearray([header])
        packet.append(byte)
    if len(packet) + 2 > max_payload:
        packets.append(bytes(packet))
        packet = bytearray([header])
    packet += bytes([stamp_byte, 0xf7])
    packets.append(bytes(packet))
    return packets


class BleMidiReader:
    """Collect complete SysEx messages from received BLE MIDI packets.

    Every status byte follows a timestamp, so high-bit bytes alternate between
    the two. Short messages, running status and system real-time are skipped.
    """

    def __init__(self):
        self.sysex = None

    def feed(self, packet):
        messages = []
        if len(packet) < 2 or packet[0] & 0xc0 != 0x80:
            self.sysex = None
            return messages
        stamp_seen = False
        for byte in packet[1:]:
            if byte < 0x80:
                if self.sysex is not None:
                    self.sysex.append(byte)
                stamp_seen = False
            elif not stamp_seen:
                stamp_seen = True
            else:
                stamp_seen = False
                if byte == 0xf7 and self.sysex is not None:
                    self.sysex.append(byte)
                    messages.append(bytes(self.sysex))
                    self.sysex = None
                elif byte == 0xf0:
                    self.sysex = bytearray([byte])
                elif byte < 0xf8:
                    self.sysex = None
        return messages


def check_stm32_only(package):
    """Decode a package and refuse one that stages anything but the STM32 application."""
    manifest, images = decode(package)
    if set(images) != {5}:
        raise UpdateError("package stages slots %s; only STM32-only packages are sent"
                          % ", ".join(r["header_key"] for r in manifest["regions"]))
    return manifest


def describe_status(status):
    names = [name for bit, name in STATUS_BITS.items() if status & bit]
    if status & ~sum(STATUS_BITS):
        names.append("unknown bits 0x%02x" % (status & ~sum(STATUS_BITS)))
    return ", ".join(names)


async def receive_first(link, timeout, parse):
    """Return parse(message) for the first received message it accepts, or None on timeout."""
    loop = asyncio.get_running_loop()
    deadline = loop.time() + timeout
    while True:
        remaining = deadline - loop.time()
        if remaining <= 0:
            return None
        try:
            message = await link.receive(remaining)
        except TimeoutError:
            return None
        result = parse(message)
        if result is not None:
            return result


def ack_status(message):
    """Status byte of an update acknowledgement, or None for any other message."""
    if len(message) == 8 and message.startswith(ACK_PREFIX):
        return message[6]
    return None


async def send_update(link, package, header_timeout=10.0, packet_timeout=2.0, progress=None):
    """Send an STM32-only package one message at a time, waiting for each ack.

    link needs async send(message) and receive(timeout). Any timeout or nonzero
    status aborts. The device's write offset advances only on a clean status, so
    after a repeated or dropped packet it stays behind; only status bits 01, 02
    and 04 stick until the next header (docs/RECOVERY.md section 7). Resending
    the expected packet could re-synchronise, but this sender does not try:
    start again from the header, which resets the device's update state.
    """
    check_stm32_only(package)
    messages = split_messages(package)
    for index, message in enumerate(messages, 1):
        await link.send(message)
        # The header and the final message wait on flash and CRC work.
        timeout = header_timeout if index in (1, len(messages)) else packet_timeout
        status = await receive_first(link, timeout, ack_status)
        if status is None:
            raise UpdateError("no acknowledgement for message %d of %d" % (index, len(messages)))
        if status:
            raise UpdateError("message %d of %d rejected: status 0x%02x (%s)"
                              % (index, len(messages), status, describe_status(status)))
        if progress:
            progress(index, len(messages))


def parse_identity_reply(message):
    """Fields of a Universal Identity Reply, or None for any other message.

    The Nordic handler 0x0002a990 reports the highest of three version strings:
    installed Nordic application, staged STM32 slot and installed Nordic
    bootloader metadata. They are sent as major, minor and patch bytes.
    """
    if len(message) != 17 or message[1] != 0x7e or message[3:5] != b"\x06\x02":
        return None
    return {"raw": message.hex(" "), "manufacturer": message[5:8].hex(" "),
            "family": message[8] | message[9] << 7, "member": message[10] | message[11] << 7,
            "version": ".".join(str(byte) for byte in message[12:15])}


async def query_identity(link, timeout=3.0):
    """Send the Universal Identity Request; return the parsed reply, or None on timeout."""
    await link.send(IDENTITY_REQUEST)
    return await receive_first(link, timeout, parse_identity_reply)
