// The LittleFoot program upload of scripts/littlefoot_upload.py, for the page. The program comes
// as the packet plan that littlefoot_compile --packets wrote (ROLI's own remote-heap diff); the
// upload renumbers it for the keyboard's topology index and packet counter, as the Python tool
// does, so the page sends the Python tool's messages byte for byte (test/littlefoot.test.mjs).
// docs/LITTLEFOOT_TOOL.md gives the sequence and its sources in ROLI's code. No DOM, no Web MIDI.
import { compareNumbers } from "./protocol.js";

// The firmware the script is for, by the version the keyboard reports (its identity reply):
// below 2.0.0, that is ROLI's 1.3.9 and c1.4.0-inofficial, "fits". From 2.2.0
// (c2.2.0-inofficial) the firmware runs no LittleFoot program: "no-scripts". 2.0.0 to 2.1.x
// (c2.0.0 and c2.1.0-inofficial, withdrawn) run programs but shape the velocity themselves, so
// the script would not play as on stock: "own-velocity".
export const NO_SCRIPTS_FROM = [2, 2, 0], OWN_VELOCITY_FROM = [2, 0, 0];
export function scriptFirmware(version) {
  if (compareNumbers(version, NO_SCRIPTS_FROM) >= 0) return "no-scripts";
  if (compareNumbers(version, OWN_VELOCITY_FROM) >= 0) return "own-velocity";
  return "fits";
}

export const HEADER = Uint8Array.of(0xf0, 0x00, 0x21, 0x10, 0x77);
export const BEGIN_API = 0, TOPOLOGY = 1, END_API = 2, PING = 3, SAVE = 5;
const COUNTER = 0x3ff; // the packet counter's 10 bits
// Milliseconds: roli_BlockImplementation.cpp's ping and roli_LittleFootRemoteHeap.h's resend.
export const PING_PERIOD = 400, RESEND_AFTER = 250, SETTLE = 1000;
// Ours: an acknowledgement from before endAPIMode may still arrive first.
export const COUNTER_WAIT = 150;

export class UploadError extends Error {}

// calculatePacketChecksum (roli_BitPackingUtilities.h) over the bytes after the device byte.
export function checksum(data) {
  let total = data.length & 0xff;
  for (const byte of data) total = (total * 3 + byte) & 0xff;
  return total & 0x7f;
}

// Fields [value, bits], low bit first, 7 bits a byte.
export function pack(fields) {
  const stream = [];
  for (const [value, bits] of fields) for (let k = 0; k < bits; k++) stream.push((value >> k) & 1);
  while (stream.length % 7) stream.push(0);
  const out = [];
  for (let j = 0; j < stream.length; j += 7) {
    let byte = 0;
    for (let k = 0; k < 7; k++) byte |= stream[j + k] << k;
    out.push(byte);
  }
  return Uint8Array.from(out);
}

export function packet(device, data) {
  return Uint8Array.from([...HEADER, device, ...data, checksum(data), 0xf7]);
}

// A device command message: type 1 (7 bits), the command (9 bits).
export function command(device, c) {
  return packet(device, pack([[1, 7], [c, 9]]));
}

function same(a, b) {
  return a.length === b.length && a.every((x, i) => x === b[i]);
}

// A shared-data-change packet with another packet index (the 16 bits after the 7-bit type) and
// device byte; the checksum follows.
export function restamp(message, index, device) {
  const data = Uint8Array.from(message.subarray(6, -2));
  if (!same(message.subarray(0, 5), HEADER) || message[message.length - 1] !== 0xf7
      || message[message.length - 2] !== checksum(data) || data[0] !== 2) {
    throw new UploadError("the plan holds a message that is not a shared-data-change packet");
  }
  for (let bit = 0; bit < 16; bit++) {
    const at = 7 + bit, byte = Math.floor(at / 7), shift = at % 7;
    data[byte] = (data[byte] & ~(1 << shift)) | (((index >> bit) & 1) << shift);
  }
  return packet(device, data);
}

// The plan's groups: lists of [index, message], each list acknowledged as a whole.
export function readPlan(text) {
  const groups = [];
  let group = [];
  for (const line of text.split("\n")) {
    if (!line.trim()) continue;
    const [kind, index, ...bytes] = line.trim().split(/\s+/);
    if (kind === "send") {
      group.push([Number(index), Uint8Array.from(bytes, (h) => parseInt(h, 16))]);
    } else if (kind === "ack") {
      if (!group.length || group[group.length - 1][0] !== Number(index)) throw new UploadError(`plan line "${line}"`);
      groups.push(group);
      group = [];
    } else {
      throw new UploadError(`plan line "${line}"`);
    }
  }
  if (!groups.length || group.length) throw new UploadError("the plan does not end with an acknowledgement");
  return groups;
}

// The plan's groups numbered on from the device's counter, for the device.
export function numbered(groups, counter, device) {
  const first = groups[0][0][0];
  return groups.map((group) => group.map(([index, message]) => {
    const n = (counter + 1 + index - first) & COUNTER;
    return [n, restamp(message, n, device)];
  }));
}

// The upload as [kind, value, note], as littlefoot_upload.steps lists it: "send" a message,
// "topology", "counter" and "ack" waits for the device (counter: for that many ms), "hold" ms
// of pings. uploadProgram sends the same messages in the same order.
export function* steps(groups, { device = 0, counter = 0, save = false, hold = SETTLE } = {}) {
  yield ["send", command(0, TOPOLOGY), "topology request"];
  yield ["topology", null, "the device's topology: one block, its index"];
  yield ["send", command(device, END_API), "endAPIMode"];
  yield ["send", command(device, BEGIN_API), "beginAPIMode"];
  yield ["counter", COUNTER_WAIT, "the device's last acknowledgement in this time: its packet counter"];
  for (const group of numbered(groups, counter, device)) {
    for (const [index, message] of group) yield ["send", message, `shared data change, packet ${index}`];
    yield ["ack", group.map(([index]) => index), `acknowledgement of packet ${group[group.length - 1][0]}`];
  }
  if (save) yield ["send", command(device, SAVE), "saveProgramAsDefault"];
  yield ["hold", hold, "pings"];
  yield ["send", command(device, END_API), "endAPIMode" + (save ? ": the device stores the program"
    : ": the device goes back to its stored program")];
}

// A packet from the device: { index, acks, blocks } (blocks: the topology's indices, or null), or
// null. The messages are read in order as ROLI's HostPacketDecoder does, up to the first it
// cannot place.
export function decode(message) {
  if (!same(message.subarray(0, 5), HEADER) || message.length < 9 || !(message[5] & 0x40)
      || message[message.length - 2] !== checksum(message.subarray(6, -2))) {
    return null;
  }
  const stream = [];
  for (const byte of message.subarray(6, -2)) for (let k = 0; k < 7; k++) stream.push((byte >> k) & 1);
  let at = 32, blocks = null;
  const acks = [];
  const take = (n) => {
    if (at + n > stream.length) throw new RangeError("end of packet");
    let value = 0;
    for (let k = 0; k < n; k++) value += stream[at + k] * 2 ** k;
    at += n;
    return value;
  };
  const fixed = { 0x05: 8, 0x10: 42, 0x11: 42, 0x12: 42, 0x13: 66, 0x14: 66, 0x15: 66, 0x20: 17, 0x21: 17, 0x28: 96 };
  try {
    while (stream.length - at >= 7) {
      const kind = take(7);
      if (kind === 0x02) {
        acks.push(take(10));
      } else if (kind === 0x01 || kind === 0x04) {
        take(8);
        const devices = take(7), connections = take(8);
        blocks = blocks || [];
        for (let d = 0; d < devices; d++) {
          take(16 * 7);
          blocks.push(take(7));
          take(6);
        }
        take(24 * connections);
      } else if (kind === 0x06 || kind === 0x07) {
        take(7);
        take(7 * take(7));
      } else if (kind === 0x18) {
        take({ 4: 104, 0: 40 }[take(4)] || 0);
      } else if (kind in fixed) {
        take(fixed[kind]);
      } else {
        break;
      }
    }
  } catch (error) {
    if (!(error instanceof RangeError)) throw error;
  }
  return { index: message[5] & 0x3f, acks, blocks };
}

// The upload on a link (send(Uint8Array), receive(ms) resolving to the next whole SysEx message
// or null), as littlefoot_upload.Session.run. Stops at the first surprise; until the save, an
// abort sends endAPIMode, on which the keyboard reloads the program it has stored.
export async function uploadProgram(link, groups, { save = true, hold = SETTLE, say = () => {}, progress = () => {},
  now = () => performance.now(), resends = 8 } = {}) {
  const state = { device: 0, lastPing: null, acks: [], blocks: null };
  const send = (message) => link.send(message);

  // Messages from the device for up to ms, a ping when one is due (once API mode is asked for).
  async function listen(ms) {
    const deadline = now() + ms;
    for (;;) {
      if (state.lastPing !== null && now() - state.lastPing >= PING_PERIOD) {
        state.lastPing = now();
        await send(command(state.device, PING));
      }
      const left = deadline - now();
      if (left <= 0) return;
      const message = await link.receive(Math.min(left, 20));
      if (message === null) continue;
      const decoded = decode(message);
      if (decoded !== null) {
        state.acks.push(...decoded.acks);
        if (decoded.blocks !== null) state.blocks = decoded.blocks;
      }
    }
  }

  async function until(done, ms) {
    const deadline = now() + ms;
    while (!done()) {
      if (now() >= deadline) return false;
      await listen(5);
    }
    return true;
  }

  let dirty = false, api = false;
  try {
    let found = false;
    for (let attempt = 0; attempt < 4 && !found; attempt++) { // ROLI's four topology requests, a second apart
      await send(command(0, TOPOLOGY));
      api = true; // any command turns API mode on in the device
      found = await until(() => state.blocks !== null, 1000);
    }
    if (!found) throw new UploadError("the keyboard did not report its topology");
    if (state.blocks.length !== 1) {
      throw new UploadError(`the keyboard reports ${state.blocks.length} joined keyboards; load the script into one keyboard at a time, not joined to another`);
    }
    state.device = state.blocks[0];
    say(`Topology: one keyboard, index ${state.device}.`);
    state.acks = [];
    await send(command(state.device, END_API));
    await send(command(state.device, BEGIN_API));
    state.lastPing = now();
    await listen(COUNTER_WAIT);
    if (!await until(() => state.acks.length > 0, 3000)) { // else its next repeat, 1 s apart at most
      throw new UploadError("no acknowledgement after beginAPIMode");
    }
    const counter = state.acks[state.acks.length - 1];
    say(`The keyboard's packet counter is ${counter}.`);
    const plan = numbered(groups, counter, state.device);
    const total = plan.reduce((n, group) => n + group.length, 0);
    let done = 0, previous = counter;
    for (const group of plan) {
      const indices = group.map(([index]) => index), last = indices[indices.length - 1];
      state.acks = [];
      let acknowledged = false;
      for (let tries = 0; tries < 1 + resends && !acknowledged; tries++) {
        for (const [, message] of group) await send(message);
        await until(() => state.acks.includes(last), RESEND_AFTER);
        const strange = state.acks.filter((a) => a !== previous && !indices.includes(a));
        if (strange.length) throw new UploadError(`the keyboard acknowledged packet ${strange[0]}, expected ${last}`);
        acknowledged = state.acks.includes(last);
      }
      if (!acknowledged) throw new UploadError(`packet ${last} not acknowledged after ${1 + resends} tries`);
      done += group.length;
      previous = last;
      progress(done, total);
    }
    say("The whole program is acknowledged; it starts now.");
    if (save) {
      dirty = true;
      await send(command(state.device, SAVE));
    }
    await listen(hold);
    await send(command(state.device, END_API));
    api = false;
  } finally {
    if (api && !dirty) {
      // the device reloads its stored program, as it does by itself 5 s after the last ping
      await send(command(state.device, END_API));
      say("endAPIMode sent: the keyboard goes back to the program it has stored.");
    }
  }
}
