// node --test web/installer/test/protocol.test.mjs
// Files only: the link here is a fake; nothing opens a MIDI port.
import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, readdirSync, readFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import * as P from "../protocol.js";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "../../..");
// The packages: LUMI_PACKAGES, else the research tree's, else what scripts/build_release.py wrote.
const RESEARCH = join(ROOT, "rea/installer-artifacts");
const ARTIFACTS = process.env.LUMI_PACKAGES || (existsSync(RESEARCH) ? RESEARCH : join(ROOT, "release"));
const VENV = join(ROOT, ".venv/bin/python");
const PYTHON = process.env.PYTHON || (existsSync(VENV) ? VENV : "python3");
const NEW = join(ARTIFACTS, "piano-m-custom-c1.4.0-inofficial.syx");
const STOCK = join(ARTIFACTS, "stock-app-only-1.3.9.syx");
const haveArtifacts = existsSync(NEW);
const sha256 = (bytes) => createHash("sha256").update(bytes).digest("hex");
const read = (path) => new Uint8Array(readFileSync(path));

function frameHeader(fields) {
  const keys = ["V", "I", "A", "a", "M", "m", "S", "s", "B", "b"];
  const body = ["ROLI BLOCKS Update", ...keys.map((k) => `${k}:${fields[k]}`)].map((l) => l + "\r\n").join("");
  const raw = Uint8Array.from(body, (c) => c.charCodeAt(0));
  return Uint8Array.from([...P.PREFIX, 0, ...raw, P.packetChecksum(raw), 0xf7]);
}

function withHeader(blob, change) {
  const messages = P.splitMessages(blob);
  const fields = P.headerFields(messages[0]);
  change(fields);
  const header = frameHeader(fields);
  const out = new Uint8Array(header.length + blob.length - messages[0].length);
  out.set(header);
  out.set(blob.subarray(messages[0].length), header.length);
  return out;
}

test("every package decodes as firmware_codec.py decodes it", { skip: !haveArtifacts }, () => {
  const files = readdirSync(ARTIFACTS).filter((f) => f.endsWith(".syx")).map((f) => join(ARTIFACTS, f));
  const firmware = process.env.ROLI_UPDATE_DIR || join(ROOT, "firmware/1.3.9/extracted");
  if (existsSync(firmware)) files.push(...readdirSync(firmware).filter((f) => f.endsWith(".syx")).map((f) => join(firmware, f)));
  const reference = execFileSync(PYTHON, [join(ROOT, "web/installer/test/python_reference.py"), ...files], { encoding: "utf8" })
    .trim().split("\n").map((line) => JSON.parse(line));
  assert.equal(reference.length, files.length);
  let accepted = 0, refused = 0;
  for (const want of reference) {
    const blob = read(want.file);
    if (want.error || want.slots.join() !== "5") {
      assert.throws(() => P.decodePackage(blob), P.PackageError, want.file);
      refused++;
      continue;
    }
    const got = P.decodePackage(blob);
    assert.equal(got.versionLine, want.version, want.file);
    assert.equal(got.device, want.device, want.file);
    assert.equal(got.messages.length, want.messages, want.file);
    assert.equal(sha256(got.image), want.image_sha256, want.file);
    assert.equal("0x" + got.finalCrc.toString(16).padStart(8, "0"), want.final_crc32, want.file);
    accepted++;
  }
  assert.ok(accepted >= 2, "accepted " + accepted);
  if (existsSync(firmware)) assert.ok(refused >= 1, "the full ROLI update must be refused");
});

test("the c1.4.0-inofficial package", { skip: !haveArtifacts }, () => {
  const got = P.decodePackage(read(NEW));
  assert.equal(got.messages.length, 1726);
  assert.equal(got.versionLine, "c1.4.0-inofficial");
  assert.deepEqual(got.version, { numbers: [1, 4, 0], word: "inofficial", build: null });
  assert.equal(sha256(got.image), "f97ded5a4d0f99d75518f60a5e8db406b1701a1f7e6a4985f63b5886217fddd7");
  assert.equal(got.finalCrc, 0x62d4e6eb);
  if (existsSync(STOCK)) assert.deepEqual(P.decodePackage(read(STOCK)).version.numbers, [1, 3, 9]);
});

test("damaged and unsuitable packages are refused", { skip: !haveArtifacts }, () => {
  const blob = read(NEW);
  const refuse = (bytes, pattern) => assert.throws(() => P.decodePackage(bytes), (e) => e instanceof P.PackageError && pattern.test(e.message));
  const flipped = blob.slice();
  flipped[P.splitMessages(blob)[0].length + 40] ^= 1;
  refuse(flipped, /checksum/);
  refuse(blob.slice(0, blob.length - 13), /header, STM32 data and one final message|final/);
  refuse(blob.slice(0, -1), /ends inside a message/);
  refuse(withHeader(blob, (f) => { f.V = "x-1.3.9"; }), /old-layout/);
  refuse(withHeader(blob, (f) => { f.V = "1.130.0"; }), /127/);
  refuse(withHeader(blob, (f) => { f.I = "seaboard"; }), /not for LUMI Keys/);
  refuse(withHeader(blob, (f) => { f.A = f.M; f.a = f.m; }), /also changes the Bluetooth chip or the start-up code/);
  refuse(withHeader(blob, (f) => { f.m = f.M; }), /length|checksum/);
  assert.equal(P.decodePackage(withHeader(blob, (f) => { f.V = "1.1.5"; })).versionLine, "1.1.5");
});

test("version lines as the Nordic reads them", () => {
  assert.deepEqual(P.parseVersion("c1.4.0-inofficial").numbers, [1, 4, 0]);
  assert.deepEqual(P.parseVersion("1.3.9").numbers, [1, 3, 9]);
  assert.deepEqual(P.parseVersion("x-1.3.9").numbers, [0, 1, 3]);
  assert.deepEqual(P.parseVersion("1.1.4-1"), { numbers: [1, 1, 4], word: "", build: 1 });
  assert.ok(P.compareNumbers([1, 4, 0], [1, 3, 9]) > 0);
});

test("identity replies and acknowledgements", () => {
  const reply = Uint8Array.from([0xf0, 0x7e, 0x7f, 0x06, 0x02, 0x00, 0x21, 0x10, 0x02, 0x00, 0x06, 0x00, 0x01, 0x04, 0x00, 0x00, 0xf7]);
  assert.deepEqual(P.parseIdentityReply(reply),
    { raw: P.hex(reply), manufacturer: P.ROLI, family: 2, member: 6, version: [1, 4, 0] });
  assert.equal(P.parseIdentityReply(reply.subarray(0, 16)), null);
  assert.equal(P.ackStatus(Uint8Array.of(0xf0, 0, 0x21, 0x10, 0x47, 0x02, 0x01, 0xf7)), 1);
  assert.equal(P.ackStatus(Uint8Array.of(0xf0, 0, 0x21, 0x10, 0x48, 0x02, 0x01, 0xf7)), null);
  assert.equal(P.describeStatus(0x29), "low battery, offset mismatch, packet checksum, header or final CRC failure");
  assert.equal(P.describeStatus(0x40), "unknown bits 0x40");
});

const toHex = (bytes) => Buffer.from(bytes).toString("hex");
const fromHex = (text) => new Uint8Array(Buffer.from(text, "hex"));

test("Bluetooth MIDI packets and replies as ble_midi.py frames and reads them", { skip: !haveArtifacts }, () => {
  const messages = P.splitMessages(read(NEW));
  const samples = [P.IDENTITY_REQUEST, messages[0], messages[1], messages[messages.length - 1], Uint8Array.of(0xf0, 0xf7),
    Uint8Array.from([0xf0, ...Array.from({ length: 300 }, (_, i) => i & 127), 0xf7])];
  const packetCases = [];
  for (const message of samples) for (const stamp of [0, 0x123, 0x1fff]) for (const payload of [4, 5, 20, 89, 255]) {
    packetCases.push([toHex(message), stamp, payload]);
  }
  const streams = packetCases.filter(([, stamp]) => stamp === 0x123)
    .map(([m, stamp, payload]) => P.blePackets(fromHex(m), stamp, payload).map(toHex));
  streams.push(
    ["8081f00102", "800381f8048282f7"], // real-time between data bytes, then the end
    ["8081f00102", "0102", "8082f7"], // a packet without a header drops the message
    ["8081f001", "80829002", "8083f7"], // a channel status inside SysEx drops it
    ["8081f07e7f0602000021100200060001040000", "8082f7", "8081f00203048182f7"],
    ["80", "8081f0f7"]);
  const want = JSON.parse(execFileSync(PYTHON, [join(ROOT, "web/installer/test/python_ble_reference.py")],
    { input: JSON.stringify({ packets: packetCases, reader: streams }), encoding: "utf8" }));
  packetCases.forEach(([m, stamp, payload], i) => {
    assert.deepEqual(P.blePackets(fromHex(m), stamp, payload).map(toHex), want.packets[i], `${m.slice(0, 16)} ${stamp} ${payload}`);
  });
  streams.forEach((stream, i) => {
    const reader = new P.BleMidiReader();
    assert.deepEqual(stream.flatMap((packet) => reader.feed(fromHex(packet))).map(toHex), want.reader[i], `stream ${i}`);
  });
  assert.throws(() => P.blePackets(P.IDENTITY_REQUEST, 0, 3), RangeError);
  assert.throws(() => P.blePackets(Uint8Array.of(0xf0, 0x80, 0xf7), 0, 20), RangeError);
});

test("every package message survives 20-byte packets", { skip: !haveArtifacts }, () => {
  const reader = new P.BleMidiReader();
  const messages = P.splitMessages(read(NEW));
  messages.forEach((message, i) => {
    const packets = P.blePackets(message, (i * 7) & 0x1fff, P.BLE_PAYLOAD);
    assert.ok(packets.every((p) => p.length <= P.BLE_PAYLOAD));
    const got = packets.flatMap((p) => reader.feed(p));
    assert.equal(got.length, 1);
    assert.deepEqual(got[0], message);
  });
});

class FakeLink {
  constructor(answer) { this.answer = answer; this.sent = []; this.inbox = []; }
  async send(message) {
    this.sent.push(message);
    const reply = this.answer(message, this.sent.length);
    if (reply) this.inbox.push(...reply);
  }
  async receive() { return this.inbox.length ? this.inbox.shift() : null; }
}
const ack = (status) => Uint8Array.of(0xf0, 0, 0x21, 0x10, 0x47, 0x02, status, 0xf7);
const noise = Uint8Array.of(0xf0, 0, 0x21, 0x10, 0x77, 0x01, 0xf7);

test("sendUpdate waits for each acknowledgement and stops at the first problem", async () => {
  const messages = Array.from({ length: 5 }, (_, i) => Uint8Array.of(0xf0, i, 0xf7));
  const seen = [];
  const good = new FakeLink(() => [noise, ack(0)]);
  await P.sendUpdate(good, messages, { progress: (i, n) => seen.push(`${i}/${n}`) });
  assert.equal(good.sent.length, 5);
  assert.deepEqual(seen, ["1/5", "2/5", "3/5", "4/5", "5/5"]);

  const battery = new FakeLink((m, n) => [ack(n === 1 ? 1 : 0)]);
  await assert.rejects(P.sendUpdate(battery, messages), (e) => e.status === 1 && /low battery/.test(e.message));
  assert.equal(battery.sent.length, 1);

  const silent = new FakeLink((m, n) => (n === 3 ? [] : [ack(0)]));
  await assert.rejects(P.sendUpdate(silent, messages, { packetTimeout: 20 }), /no acknowledgement for message 3 of 5/);
  assert.equal(silent.sent.length, 3);
});

test("queryIdentity skips other messages", async () => {
  const reply = Uint8Array.from([0xf0, 0x7e, 0x7f, 0x06, 0x02, 0x00, 0x21, 0x10, 0x02, 0x00, 0x06, 0x00, 0x01, 0x03, 0x09, 0x00, 0xf7]);
  const link = new FakeLink(() => [noise, reply]);
  assert.deepEqual((await P.queryIdentity(link)).version, [1, 3, 9]);
  assert.deepEqual(link.sent, [P.IDENTITY_REQUEST]);
  assert.equal(await P.queryIdentity(new FakeLink(() => []), 10), null);
});
