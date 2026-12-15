"""Verified MSB-first wire decoder for the supplied ROLI lightkey 1.3.9.

This module never accesses hardware. Older syx_* scripts are failed hypotheses.
Run: python3 scripts/firmware_codec.py INPUT.syx OUTPUT_DIRECTORY
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib


PREFIX = bytes.fromhex("f0 00 21 10 47")
REGIONS = {4: "A", 5: "M", 7: "B"}
TITLE = b"ROLI BLOCKS Update"
HEADER_KEYS = ("V", "I", "A", "a", "M", "m", "S", "s", "B", "b")
# Normal-layout staging capacities from the Nordic slot tables.
SLOT_CAPACITY = {4: 0x17fe4, 5: 0x1cfe4, 7: 0x3fe4}
STM32_BASE = 0x08020000
# The Nordic bootloader treats an initial SP above 0x2001efff as an installed
# application; anything lower makes it reprogram the STM32 on every cold boot.
STM32_MIN_SP = 0x2001f000
STM32_RAM_TOP = 0x20020000


def packet_checksum(data):
    """Device routine 0x2e978: init FF, right shift/XOR 48, complement low 7."""
    crc = 255
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x48 if crc & 1 else 0)
    return (~crc) & 127


def pack7(data):
    """Group an MSB-first octet stream into seven-bit wire bytes, zero padded."""
    out = bytearray()
    accumulator = bits = 0
    for byte in data:
        accumulator = (accumulator << 8) | byte
        bits += 8
        while bits >= 7:
            bits -= 7
            out.append((accumulator >> bits) & 127)
    if bits:
        out.append((accumulator << (7 - bits)) & 127)
    return bytes(out)


def unpack7(wire):
    """Inverse of pack7; reject nonzero padding and non-seven-bit bytes."""
    out = bytearray()
    accumulator = bits = 0
    for byte in wire:
        if byte > 127:
            raise ValueError("non-seven-bit wire byte")
        accumulator = (accumulator << 7) | byte
        bits += 7
        if bits >= 8:
            bits -= 8
            out.append((accumulator >> bits) & 255)
    if accumulator & ((1 << bits) - 1):
        raise ValueError("nonzero trailing padding bits")
    return bytes(out)


def split_messages(blob):
    messages = []
    pos = 0
    while pos < len(blob):
        end = blob.find(b"\xf7", pos)
        if end < 0:
            raise ValueError("unterminated message")
        message = blob[pos:end + 1]
        if not message.startswith(PREFIX) or any(b > 127 for b in message[1:-1]):
            raise ValueError("invalid frame at offset %d" % pos)
        messages.append(message)
        pos = end + 1
    return messages


def header_fields(message):
    """Read header lines in the fixed order parsed by Nordic 0x00032400.

    The device reads one CRLF-terminated line per key without searching, at most
    20 bytes each, so line order and length are part of the format. An empty
    value marks an absent slot.
    """
    if message[5] != 0 or not message[6:-2].startswith(TITLE + b"\r\n"):
        raise ValueError("missing firmware header")
    lines = message[6:-2].split(b"\r\n")
    if len(lines) != len(HEADER_KEYS) + 2 or lines[-1]:
        raise ValueError("header does not have the device's fixed line layout")
    fields = {}
    for key, line in zip(HEADER_KEYS, lines[1:-1]):
        if not line.startswith(key.encode() + b":") or len(line) > 20:
            raise ValueError("header does not have the device's fixed line layout")
        fields[key] = line[2:]
    return fields


def header_body(fields):
    """Inverse of header_fields."""
    lines = [TITLE] + [key.encode() + b":" + fields[key] for key in HEADER_KEYS]
    return b"".join(line + b"\r\n" for line in lines)


def field_u32(fields, key):
    raw = unpack7(fields[key])
    if len(raw) != 4:
        raise ValueError("field %s is not a uint32" % key)
    return struct.unpack("<I", raw)[0]


def frame(command, raw):
    wire = raw if command == 0 else pack7(raw)
    return PREFIX + bytes([command]) + wire + bytes([packet_checksum(raw), 247])


def decode(blob):
    messages = split_messages(blob)
    fields = header_fields(messages[0])
    if [m[5] for m in messages].count(0) != 1:
        raise ValueError("expected exactly one header")
    if [m[5] for m in messages].count(1) != 1:
        raise ValueError("expected exactly one final message")
    if fields["S"] or fields["s"]:
        raise ValueError("S slot is not supported")
    for index, message in enumerate(messages):
        command = message[5]
        if command not in (0, 1, 4, 5, 7):
            raise ValueError("unsupported command")
        decoded_body = message[6:-2] if command == 0 else unpack7(message[6:-2])
        if packet_checksum(decoded_body) != message[-2]:
            raise ValueError("packet checksum mismatch at message %d" % index)
    result = {"source_sha256": hashlib.sha256(blob).hexdigest(),
              "version": fields["V"].decode("ascii"),
              "device": fields["I"].decode("ascii"),
              "messages": len(messages), "regions": []}
    images = {}
    for command, key in REGIONS.items():
        packets = [m for m in messages if m[5] == command]
        if not fields[key] and not fields[key.lower()]:
            if packets:
                raise ValueError("packets for absent region %s" % key)
            continue
        image = bytearray()
        for index, message in enumerate(packets):
            # 78 wire bytes = 544 data bits plus two zero padding bits.
            if len(message) != 86:
                raise ValueError("unexpected data message size")
            decoded = unpack7(message[6:-2])
            if len(decoded) != 68 or pack7(decoded) != message[6:-2]:
                raise ValueError("packet codec round-trip failed")
            address = struct.unpack_from("<I", decoded)[0]
            if address != index * 64:
                raise ValueError("noncontiguous or out-of-order packet")
            image.extend(decoded[4:])
        size = field_u32(fields, key.lower())
        expected_sum = field_u32(fields, key)
        if not 0 < size <= len(image) or len(image) - size >= 64:
            raise ValueError("invalid region length")
        if size > SLOT_CAPACITY[command]:
            raise ValueError("region %s exceeds its slot capacity" % key)
        if any(byte != 255 for byte in image[size:]):
            raise ValueError("non-FF final packet padding")
        raw = bytes(image[:size])
        checksum = (-sum(raw)) & 0xffffffff
        if checksum != expected_sum:
            raise ValueError("region additive checksum mismatch")
        stack, reset = struct.unpack_from("<II", raw)
        result["regions"].append({"command": command, "header_key": key,
            "file": "cmd%02x.bin" % command, "size": size,
            "packet_count": len(packets), "padding": len(image) - size,
            "sha256": hashlib.sha256(raw).hexdigest(),
            "negative_byte_sum32": "0x%08x" % checksum,
            "initial_sp": "0x%08x" % stack, "reset_vector": "0x%08x" % reset})
        images[command] = raw
    if not images:
        raise ValueError("no image regions")
    final = messages[-1]
    if final[5] != 1 or len(final) != 13:
        raise ValueError("unexpected final message")
    expected_crc = struct.unpack("<I", unpack7(final[6:-2]))[0]
    # The device's finalizer covers only slots with a nonzero length.
    actual_crc = zlib.crc32(b"".join(images.values()))
    if expected_crc != actual_crc:
        raise ValueError("final CRC-32 mismatch")
    result["final_crc32"] = "0x%08x" % expected_crc
    result["packet_checksum_status"] = "all %d verified" % len(messages)
    return result, images


def assemble(fields, images):
    """Frame a header and the given images; slots missing from images are left empty."""
    fields = dict(fields)
    for command, key in REGIONS.items():
        image = images.get(command)
        fields[key] = b"" if image is None else pack7(
            struct.pack("<I", (-sum(image)) & 0xffffffff))
        fields[key.lower()] = b"" if image is None else pack7(struct.pack("<I", len(image)))
    for key, value in fields.items():
        if b"\r\n" in value:
            raise ValueError("header field %s contains CR LF, which ends a device header line" % key)
    out = [frame(0, header_body(fields))]
    for command in REGIONS:
        image = images.get(command, b"")
        for offset in range(0, len(image), 64):
            raw = struct.pack("<I", offset) + image[offset:offset + 64].ljust(64, b"\xff")
            out.append(frame(command, raw))
    present = b"".join(images[c] for c in REGIONS if c in images)
    out.append(frame(1, struct.pack("<I", zlib.crc32(present))))
    package = b"".join(out)
    decode(package)
    return package


def rebuild(template, images=None):
    """Rebuild frames and all integrity fields; allow only same-size replacements.

    Template-specific layout restrictions are deliberate: larger images and
    other device/firmware revisions require separate memory-map validation.
    This creates file bytes only. It does not make a modified image safe to run.
    """
    manifest, originals = decode(template)
    images = originals if images is None else images
    if set(images) != set(originals):
        raise ValueError("replacement command set differs")
    for command, original in originals.items():
        if len(images[command]) != len(original):
            raise ValueError("only same-size image replacements are supported")
    return assemble(header_fields(split_messages(template)[0]), images)


def check_stm32_image(image):
    """Reject images the stock bootloader would mishandle at 0x08020000."""
    if not 8 <= len(image) <= SLOT_CAPACITY[5]:
        raise ValueError("STM32 image size outside 8..0x%x bytes" % SLOT_CAPACITY[5])
    stack, reset = struct.unpack_from("<II", image)
    if not STM32_MIN_SP <= stack <= STM32_RAM_TOP or stack & 3:
        raise ValueError("initial stack pointer 0x%08x outside 0x%08x..0x%08x"
                         % (stack, STM32_MIN_SP, STM32_RAM_TOP))
    if not reset & 1 or not STM32_BASE + 8 <= reset - 1 < STM32_BASE + len(image):
        raise ValueError("reset vector 0x%08x is not Thumb code inside the image" % reset)


def build_stm32_only(template, image=None, version=None):
    """Package that stages only the STM32 application slot (command 05).

    The template supplies the V and I header lines; image defaults to its stock
    STM32 application, version to the template's V value. The Nordic copies the
    V value into the slot's record and the STM32 reports it (STM32_CONTRACT.md,
    "Version query"). Nordic application and bootloader slots stay empty, so
    the device leaves their staged copies alone. This creates file bytes only.
    """
    _, originals = decode(template)
    image = originals[5] if image is None else bytes(image)
    check_stm32_image(image)
    fields = header_fields(split_messages(template)[0])
    if version is not None:
        value = version.encode("ascii")
        # The device reads at most 20 bytes a line, "V:" included.
        if not 0 < len(value) <= 18 or not all(0x21 <= byte <= 0x7E for byte in value):
            raise ValueError("version %r: 1 to 18 printable ASCII characters" % version)
        fields["V"] = value
    return assemble(fields, {5: image})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    manifest, images = decode(args.input.read_bytes())
    args.output.mkdir(parents=True, exist_ok=True)
    for command, raw in images.items():
        (args.output / ("cmd%02x.bin" % command)).write_bytes(raw)
    text = json.dumps(manifest, indent=2) + "\n"
    (args.output / "manifest.json").write_text(text)
    print(text, end="")


if __name__ == "__main__":
    main()
