// node --test web/installer/test/littlefoot.test.mjs
// Files only: the keyboard here is a fake; nothing opens a MIDI port. The messages are compared
// with scripts/littlefoot_upload.py's, which loaded the published program, the cubic script for
// stock behaviour, on both keyboards (2026-11-25) and which scripts/littlefoot_offline_check.py
// ran against the firmware offline.
import { test } from "node:test";
import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import * as L from "../littlefoot.js";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "../../..");
const VENV = join(ROOT, ".venv/bin/python");
const PYTHON = process.env.PYTHON || (existsSync(VENV) ? VENV : "python3");
const REFERENCE = join(ROOT, "web/installer/test/python_littlefoot_reference.py");
const PROGRAMS = ["cubic"].map((name) => join(ROOT, `web/installer/programs/${name}.packets.txt`));
const PACKETS = [47];
const hex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
const python = (...args) => JSON.parse(execFileSync(PYTHON, [REFERENCE, ...args], { encoding: "utf8" }));

// A device packet as the decoder reads it: 32 bits of time stamp, then the items.
function devicePacket(index, items, stamp = 12345) {
  return L.packet(0x40 | index, L.pack([[stamp, 32], ...items]));
}
const ack = (counter) => [[0x02, 7], [counter, 10]];
function topology(indices, connections = 0) {
  const items = [[0x01, 7], [0x01, 8], [indices.length, 7], [connections, 8]];
  for (const index of indices) {
    for (const c of "LKB0000000000001") items.push([c.charCodeAt(0), 7]);
    items.push([index, 7], [0x2a, 6]);
  }
  for (let k = 0; k < connections; k++) items.push([0xabcdef, 24]);
  return items;
}

test("the script is loaded only on the firmware it is for", () => {
  for (const version of [[1, 3, 9], [1, 4, 0], [1, 9, 127]]) assert.equal(L.scriptFirmware(version), "fits");
  for (const version of [[2, 0, 0], [2, 1, 0], [2, 1, 127]]) assert.equal(L.scriptFirmware(version), "own-velocity");
  for (const version of [[2, 2, 0], [2, 2, 1], [2, 10, 0], [3, 0, 0]]) assert.equal(L.scriptFirmware(version), "no-scripts");
});

test("the upload's messages are littlefoot_upload.py's, for each published program", () => {
  for (const [k, plan] of PROGRAMS.entries()) {
    const groups = L.readPlan(readFileSync(plan, "utf8"));
    assert.equal(groups.reduce((n, g) => n + g.length, 0), PACKETS[k]);
    for (const [device, counter] of [[63, 0], [16, 0], [0, 0], [5, 5], [62, 1000], [1, 1023]]) {
      for (const save of [true, false]) {
        const mine = [...L.steps(groups, { device, counter, save })].filter(([kind]) => kind === "send").map(([, m]) => hex(m));
        assert.deepEqual(mine, python("steps", plan, String(device), String(counter), save ? "1" : "0"),
          `${plan} device ${device} counter ${counter} save ${save}`);
      }
    }
  }
});

test("device packets are read as littlefoot_upload.decode reads them", () => {
  const packets = [
    devicePacket(63, ack(0)),
    devicePacket(16, [...ack(1023), ...ack(5)]),
    devicePacket(63, topology([63])),
    devicePacket(16, topology([16, 63], 2)),
    devicePacket(63, [[0x05, 7], [0x12, 8], ...ack(7)]),
    devicePacket(63, [[0x18, 7], [4, 4], [0, 104], ...ack(9)]),
    devicePacket(63, [[0x06, 7], [3, 7], [2, 7], [0x41, 7], [0x42, 7], ...ack(11)]),
    devicePacket(63, [[0x7d, 7], ...ack(13)]), // unknown: read up to it
    devicePacket(63, [[0x02, 7], [3, 5]]), // cut short
    L.packet(0x3f, L.pack([[0, 32], ...ack(1)])), // not from a device
    Uint8Array.from([...devicePacket(63, ack(1)).subarray(0, -2), 0, 0xf7]), // checksum
  ];
  const want = python("decode", ...packets.map(hex));
  const mine = packets.map((p) => L.decode(p));
  assert.deepEqual(mine, want);
  assert.deepEqual(mine[3].blocks, [16, 63]);
  assert.deepEqual(mine[1].acks, [1023, 5]);
});

test("a damaged plan is refused", () => {
  const text = readFileSync(PROGRAMS[0], "utf8");
  assert.equal(L.readPlan(text.split("\n").slice(0, 3).join("\n")).length, 1);
  assert.throws(() => L.readPlan(text.split("\n").slice(0, 2).join("\n")), L.UploadError);
  assert.throws(() => L.readPlan("ack 1\n"), L.UploadError);
  const bad = text.replace(/^send 1 (.*) ([0-9a-f]{2}) f7$/m, (_, body, sum) => `send 1 ${body} ${sum === "00" ? "01" : "00"} f7`);
  assert.throws(() => [...L.steps(L.readPlan(bad))], L.UploadError);
});

// A keyboard as the upload meets it, on a virtual clock: receive() returns what is queued, or
// lets the time run out. It acknowledges the last packet of each group (lasts); options lose
// a group's first acknowledgement, never acknowledge a group, or acknowledge a wrong packet.
function fields(message) {
  const bits = [];
  for (const byte of message.subarray(6, -2)) for (let k = 0; k < 7; k++) bits.push((byte >> k) & 1);
  return (from, n) => bits.slice(from, from + n).reduce((v, b, k) => v + b * 2 ** k, 0);
}
const commandOf = (message) => (fields(message)(0, 7) === 1 ? fields(message)(7, 9) : null);

class FakeKeyboard {
  constructor({ index = 63, blocks = [index], counter = 0, topology = true, lasts = [], loseOnce = null, never = null, wrong = null }) {
    Object.assign(this, { index, blocks, counter, topology, lasts, loseOnce, never, wrong });
    this.t = 0;
    this.queue = [];
    this.sent = [];
    this.lost = false;
  }

  now = () => this.t;

  async send(message) {
    this.sent.push(message);
    this.t += 1;
    const field = fields(message), type = field(0, 7);
    if (type === 1) {
      const c = field(7, 9);
      if (c === L.TOPOLOGY && this.topology) this.queue.push(devicePacket(this.index, topology(this.blocks)));
      if (c === L.BEGIN_API) this.queue.push(devicePacket(this.index, ack(this.counter)));
    } else if (type === 2) {
      const n = field(7, 16), group = this.lasts.indexOf(n);
      if (group < 0 || group === this.never) return;
      if (group === this.loseOnce && !this.lost) {
        this.lost = true;
        return;
      }
      this.queue.push(devicePacket(this.index, ack(group === this.wrong ? n + 7 : n)));
    }
  }

  async receive(ms) {
    if (this.queue.length) return this.queue.shift();
    this.t += ms;
    return null;
  }

  commands() {
    return this.sent.map(commandOf).filter((c) => c !== null);
  }
}

function run(options) {
  const groups = L.readPlan(readFileSync(PROGRAMS[0], "utf8"));
  const index = options.index ?? 63, counter = options.counter ?? 0;
  const lasts = L.numbered(groups, counter, index).map((group) => group.at(-1)[0]);
  const keyboard = new FakeKeyboard({ ...options, lasts });
  const said = [];
  const done = L.uploadProgram(keyboard, groups, { now: keyboard.now, say: (s) => said.push(s) });
  return { groups, keyboard, said, done };
}

test("an upload sends littlefoot_upload.py's messages, with pings, and saves", async () => {
  for (const [index, counter] of [[63, 0], [16, 5], [1, 1020]]) {
    const { groups, keyboard, said, done } = run({ index, counter });
    await done;
    const withoutPings = keyboard.sent.filter((m) => commandOf(m) !== L.PING).map(hex);
    const want = [...L.steps(groups, { device: index, counter, save: true })].filter(([kind]) => kind === "send").map(([, m]) => hex(m));
    assert.deepEqual(withoutPings, want);
    assert.ok(keyboard.commands().filter((c) => c === L.PING).length >= 2, "pings while API mode is open");
    assert.equal(keyboard.commands().at(-1), L.END_API);
    assert.ok(said.includes(`Topology: one keyboard, index ${index}.`));
    assert.ok(said.includes(`The keyboard's packet counter is ${counter}.`));
  }
});

test("a lost acknowledgement sends the group again", async () => {
  const { groups, keyboard, done } = run({ loseOnce: 3 });
  await done;
  assert.equal(keyboard.sent.filter((m) => fields(m)(0, 7) === 2).length, PACKETS[0] + groups[3].length);
  assert.ok(keyboard.commands().includes(L.SAVE));
  assert.equal(keyboard.commands().at(-1), L.END_API);
});

test("surprises stop the upload and send endAPIMode, nothing saved", async () => {
  for (const [options, pattern] of [
    [{ blocks: [16, 63] }, /2 joined keyboards/],
    [{ topology: false }, /did not report its topology/],
    [{ wrong: 4 }, /acknowledged packet \d+, expected \d+/],
    [{ never: 2 }, /not acknowledged after 9 tries/],
  ]) {
    const { keyboard, done } = run(options);
    await assert.rejects(done, (e) => e instanceof L.UploadError && pattern.test(e.message), JSON.stringify(options));
    const commands = keyboard.commands();
    assert.equal(commands.at(-1), L.END_API, JSON.stringify(options));
    assert.ok(!commands.includes(L.SAVE), "nothing saved");
    if (options.topology === false) assert.equal(commands.filter((c) => c === L.TOPOLOGY).length, 4);
  }
});
