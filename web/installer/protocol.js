// The update protocol of the LUMI Keys' Nordic application, as the Python tools
// use it: package checks from scripts/firmware_codec.py (decode, header_fields,
// check_stm32_image), the send loop and replies from scripts/ble_midi.py. No DOM,
// no Web MIDI: app.js supplies the link, and the Node tests a fake one.

export const PREFIX = Uint8Array.of(0xf0, 0x00, 0x21, 0x10, 0x47);
export const IDENTITY_REQUEST = Uint8Array.of(0xf0, 0x7e, 0x7f, 0x06, 0x01, 0xf7);
export const RESTART = Uint8Array.of(0xf0, 0x00, 0x21, 0x10, 0x49, 0xf7);
export const ROLI = "00 21 10";
// LUMI Keys, both the Block and the Piano M.
export const LUMI_KEYS = { family: 0x0002, member: 0x0006 };
export const STATUS_BITS = { 0x01: "low battery", 0x08: "offset mismatch",
  0x20: "packet checksum, header or final CRC failure" };

const TITLE = "ROLI BLOCKS Update";
const HEADER_KEYS = ["V", "I", "A", "a", "M", "m", "S", "s", "B", "b"];
const STM32_CAPACITY = 0x1cfe4;
const STM32_BASE = 0x08020000;
// The Nordic bootloader treats an initial SP above 0x2001efff as an installed
// application; anything lower makes it reprogram the STM32 on every cold boot.
const STM32_MIN_SP = 0x2001f000;
const STM32_RAM_TOP = 0x20020000;
// A version not newer than 1.1.4-1 sends the Nordic down its legacy-layout path.
const LEGACY = [1, 1, 4];

export class PackageError extends Error {}
export class UpdateError extends Error {}

export function hex(bytes) {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join(" ");
}

// Device routine 0x2e978: init FF, right shift/XOR 48, complement low 7.
export function packetChecksum(data) {
  let crc = 255;
  for (const byte of data) {
    crc ^= byte;
    for (let i = 0; i < 8; i++) crc = (crc >> 1) ^ (crc & 1 ? 0x48 : 0);
  }
  return ~crc & 127;
}

// Seven-bit wire bytes, MSB first, to octets; nonzero padding is refused.
export function unpack7(wire) {
  const out = [];
  let accumulator = 0, bits = 0;
  for (const byte of wire) {
    if (byte > 127) throw new PackageError("a byte above 127 inside a message");
    accumulator = ((accumulator << 7) | byte) & 0x7fff;
    bits += 7;
    if (bits >= 8) {
      bits -= 8;
      out.push((accumulator >> bits) & 255);
    }
  }
  if (accumulator & ((1 << bits) - 1)) throw new PackageError("nonzero padding bits");
  return Uint8Array.from(out);
}

const CRC_TABLE = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});

export function crc32(data) {
  let c = 0xffffffff;
  for (const byte of data) c = CRC_TABLE[(c ^ byte) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function u32(bytes, offset = 0) {
  return (bytes[offset] | bytes[offset + 1] << 8 | bytes[offset + 2] << 16 | bytes[offset + 3] << 24) >>> 0;
}

function startsWith(bytes, prefix) {
  return bytes.length >= prefix.length && prefix.every((b, i) => bytes[i] === b);
}

export function splitMessages(blob) {
  const messages = [];
  let pos = 0;
  while (pos < blob.length) {
    const end = blob.indexOf(0xf7, pos);
    if (end < 0) throw new PackageError("the file ends inside a message");
    const message = blob.subarray(pos, end + 1);
    if (!startsWith(message, PREFIX) || message.subarray(1, -1).some((b) => b > 127)) {
      throw new PackageError(`not a ROLI update message at byte ${pos}`);
    }
    messages.push(message);
    pos = end + 1;
  }
  if (!messages.length) throw new PackageError("the file is empty");
  return messages;
}

// The device reads one CRLF-terminated line per key, in this order, at most 20
// bytes each (Nordic 0x00032400), so line order and length are part of the format.
export function headerFields(message) {
  const body = String.fromCharCode(...message.subarray(6, -2));
  if (message[5] !== 0 || !body.startsWith(TITLE + "\r\n")) {
    throw new PackageError("the first message is not a firmware header");
  }
  const lines = body.split("\r\n");
  if (lines.length !== HEADER_KEYS.length + 2 || lines[lines.length - 1]) {
    throw new PackageError("the header does not have the device's fixed line layout");
  }
  const fields = {};
  HEADER_KEYS.forEach((key, i) => {
    const line = lines[i + 1];
    if (!line.startsWith(key + ":") || line.length > 20) {
      throw new PackageError("the header does not have the device's fixed line layout");
    }
    fields[key] = line.slice(2);
  });
  return fields;
}

function fieldU32(fields, key) {
  const raw = unpack7(Uint8Array.from(fields[key], (c) => c.charCodeAt(0)));
  if (raw.length !== 4) throw new PackageError(`header field ${key} is not a 32-bit number`);
  return u32(raw);
}

// The Nordic's reading of a version line (STM32_CONTRACT.md, "Version query"):
// at most 20 characters split on "." and "-"; major, minor and patch keep their
// digits only; after them an all-letter field is the word, digits the build.
export function parseVersion(text) {
  const fields = text.slice(0, 20).split(/[.-]/);
  const number = (field) => Number((field || "").replace(/\D/g, "") || "0");
  const version = { numbers: [0, 1, 2].map((i) => number(fields[i])), word: "", build: null };
  for (const field of fields.slice(3)) {
    if (/^[A-Za-z]+$/.test(field) && !version.word) version.word = field;
    else if (/^\d+$/.test(field) && version.build === null) version.build = Number(field);
  }
  return version;
}

export function compareNumbers(a, b) {
  for (let i = 0; i < 3; i++) if (a[i] !== b[i]) return a[i] - b[i];
  return 0;
}

// Images the stock bootloader would mishandle at 0x08020000 are refused.
export function checkStm32Image(image) {
  if (image.length < 8 || image.length > STM32_CAPACITY) {
    throw new PackageError(`the STM32 image is ${image.length} bytes, outside 8..${STM32_CAPACITY}`);
  }
  const stack = u32(image, 0), reset = u32(image, 4);
  if (stack < STM32_MIN_SP || stack > STM32_RAM_TOP || stack & 3) {
    throw new PackageError(`the image's initial stack pointer 0x${stack.toString(16)} is outside the STM32's RAM`);
  }
  if (!(reset & 1) || reset - 1 < STM32_BASE + 8 || reset - 1 >= STM32_BASE + image.length) {
    throw new PackageError(`the image's reset vector 0x${reset.toString(16)} is not code inside the image`);
  }
}

// Everything the page needs from a package, or a PackageError. Only packages
// that stage the STM32 application alone are accepted: the Nordic application
// and the bootloader are never sent.
export function decodePackage(blob) {
  const messages = splitMessages(blob);
  const fields = headerFields(messages[0]);
  const commands = messages.map((m) => m[5]);
  if (fields.A || fields.a || fields.B || fields.b || fields.S || fields.s
      || commands.some((c) => c === 4 || c === 7)) {
    throw new PackageError("it also changes the Bluetooth chip or the start-up code, as ROLI's full update file does; this page installs only packages that change the main program alone");
  }
  if (!fields.M || !fields.m) throw new PackageError("the package carries no STM32 application");
  if (commands[0] !== 0 || commands[commands.length - 1] !== 1
      || commands.slice(1, -1).some((c) => c !== 5) || messages.length < 3) {
    throw new PackageError("the messages are not a header, STM32 data and one final message");
  }
  if (!fields.I.startsWith("lightkey")) {
    throw new PackageError(`the package is for "${fields.I}", not for LUMI Keys ("lightkey")`);
  }
  messages.forEach((message, index) => {
    const body = index === 0 ? message.subarray(6, -2) : unpack7(message.subarray(6, -2));
    if (packetChecksum(body) !== message[message.length - 2]) {
      throw new PackageError(`message ${index + 1} fails its checksum`);
    }
  });
  const data = messages.slice(1, -1);
  const image = new Uint8Array(data.length * 64);
  data.forEach((message, index) => {
    if (message.length !== 86) throw new PackageError(`data message ${index + 1} has an unexpected size`);
    const decoded = unpack7(message.subarray(6, -2));
    if (u32(decoded) !== index * 64) throw new PackageError("the data messages are out of order");
    image.set(decoded.subarray(4), index * 64);
  });
  const size = fieldU32(fields, "m");
  if (!(size > 0 && size <= image.length && image.length - size < 64)) {
    throw new PackageError("the header's image length does not match the data");
  }
  if (image.subarray(size).some((b) => b !== 255)) throw new PackageError("the last data message is not padded with FF");
  const stm32 = image.slice(0, size);
  let sum = 0;
  for (const byte of stm32) sum = (sum + byte) >>> 0;
  if (((-sum) >>> 0) !== fieldU32(fields, "M")) throw new PackageError("the image fails the header's checksum");
  const final = messages[messages.length - 1];
  if (final.length !== 13) throw new PackageError("unexpected final message");
  const finalCrc = u32(unpack7(final.subarray(6, -2)));
  if (finalCrc !== crc32(stm32)) throw new PackageError("the image fails the final CRC-32");
  checkStm32Image(stm32);
  const version = parseVersion(fields.V);
  if (version.numbers.some((n) => n > 127)) {
    throw new PackageError(`version line "${fields.V}": the keyboard reports each number in 7 bits, so none may exceed 127`);
  }
  if (compareNumbers(version.numbers, LEGACY) <= 0) {
    throw new PackageError(`version line "${fields.V}" reads as ${version.numbers.join(".")}, which would send the keyboard down its old-layout install path`);
  }
  return { messages, versionLine: fields.V, version, device: fields.I, image: stm32, finalCrc };
}

// Bluetooth MIDI, as scripts/ble_midi.py frames it. Packets follow the Nordic's decoder at
// 0x00029d04, which is stricter than the BLE MIDI specification: the timestamp before F7
// must equal the one before F0, and must share a Bluetooth packet with the F7.
export const MIDI_SERVICE = "03b80e5a-ede8-4b33-a751-6ce34ec4c700";
export const MIDI_CHARACTERISTIC = "7772e5db-3868-4112-a1a9-f2669d106bf3";
// Web Bluetooth does not tell a page the link's packet size. 20 bytes fit every link (the
// smallest ATT MTU, 23), and the install model passes them through the Nordic's decoder.
export const BLE_PAYLOAD = 20;
// The device decoder indexes a packet with an 8-bit counter.
const MAX_PACKET = 255;

// One SysEx message as Bluetooth MIDI packets of at most maxPayload bytes.
export function blePackets(message, stamp, maxPayload) {
  if (!(maxPayload >= 4 && maxPayload <= MAX_PACKET)) throw new RangeError(`packet size must be 4..${MAX_PACKET} bytes`);
  if (message.length < 2 || message[0] !== 0xf0 || message[message.length - 1] !== 0xf7
      || message.subarray(1, -1).some((b) => b > 127)) {
    throw new RangeError("not a SysEx message");
  }
  const header = 0x80 | ((stamp >> 7) & 0x3f);
  const stampByte = 0x80 | (stamp & 0x7f);
  const packets = [];
  let packet = [header, stampByte, 0xf0];
  for (const byte of message.subarray(1, -1)) {
    if (packet.length === maxPayload) {
      packets.push(Uint8Array.from(packet));
      packet = [header];
    }
    packet.push(byte);
  }
  if (packet.length + 2 > maxPayload) {
    packets.push(Uint8Array.from(packet));
    packet = [header];
  }
  packet.push(stampByte, 0xf7);
  packets.push(Uint8Array.from(packet));
  return packets;
}

// Complete SysEx messages from received Bluetooth MIDI packets. Every status byte follows a
// timestamp, so high-bit bytes alternate between the two. Short messages, running status
// and system real-time are skipped.
export class BleMidiReader {
  constructor() {
    this.sysex = null;
  }

  feed(packet) {
    const messages = [];
    if (packet.length < 2 || (packet[0] & 0xc0) !== 0x80) {
      this.sysex = null;
      return messages;
    }
    let stampSeen = false;
    for (const byte of packet.subarray(1)) {
      if (byte < 0x80) {
        if (this.sysex !== null) this.sysex.push(byte);
        stampSeen = false;
      } else if (!stampSeen) {
        stampSeen = true;
      } else {
        stampSeen = false;
        if (byte === 0xf7 && this.sysex !== null) {
          this.sysex.push(byte);
          messages.push(Uint8Array.from(this.sysex));
          this.sysex = null;
        } else if (byte === 0xf0) {
          this.sysex = [byte];
        } else if (byte < 0xf8) {
          this.sysex = null;
        }
      }
    }
    return messages;
  }
}

export function parseIdentityReply(message) {
  if (message.length !== 17 || message[1] !== 0x7e || message[3] !== 0x06 || message[4] !== 0x02) return null;
  return { raw: hex(message), manufacturer: hex(message.subarray(5, 8)),
    family: message[8] | message[9] << 7, member: message[10] | message[11] << 7,
    version: [message[12], message[13], message[14]] };
}

export function ackStatus(message) {
  if (message.length === 8 && startsWith(message, PREFIX) && message[5] === 0x02) return message[6];
  return null;
}

export function describeStatus(status) {
  const names = Object.entries(STATUS_BITS).filter(([bit]) => status & bit).map(([, name]) => name);
  const known = Object.keys(STATUS_BITS).reduce((a, b) => a | b, 0);
  if (status & ~known) names.push(`unknown bits 0x${(status & ~known).toString(16).padStart(2, "0")}`);
  return names.join(", ");
}

// link: send(Uint8Array) and receive(milliseconds), which resolves to the next
// whole SysEx message or to null when the time runs out.
export async function receiveFirst(link, timeout, parse, now = () => Date.now()) {
  const deadline = now() + timeout;
  for (;;) {
    const remaining = deadline - now();
    if (remaining <= 0) return null;
    const message = await link.receive(remaining);
    if (message === null) return null;
    const result = parse(message);
    if (result !== null) return result;
  }
}

export async function queryIdentity(link, timeout = 3000) {
  await link.send(IDENTITY_REQUEST);
  return receiveFirst(link, timeout, parseIdentityReply);
}

// One message at a time, each waiting for its acknowledgement. Any timeout or
// nonzero status aborts: the device's write offset only advances on a clean
// status, so the only way on is from the header again (docs/RECOVERY.md section 7).
export async function sendUpdate(link, messages, { headerTimeout = 10000, packetTimeout = 2000, progress } = {}) {
  for (let index = 1; index <= messages.length; index++) {
    await link.send(messages[index - 1]);
    // The header and the final message wait on flash and CRC work.
    const timeout = index === 1 || index === messages.length ? headerTimeout : packetTimeout;
    const status = await receiveFirst(link, timeout, ackStatus);
    if (status === null) {
      throw new UpdateError(`no acknowledgement for message ${index} of ${messages.length}`);
    }
    if (status) {
      const error = new UpdateError(`message ${index} of ${messages.length} refused: status 0x${status.toString(16).padStart(2, "0")} (${describeStatus(status)})`);
      error.status = status;
      throw error;
    }
    if (progress) progress(index, messages.length);
  }
}
