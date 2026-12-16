// Web MIDI for both pages, the firmware installer (app.js) and the script loader
// (script/script.js): MIDI access, the keyboard's port, a link that queues the SysEx it receives,
// and the identity check that comes before anything else is sent. Only the port chosen is opened.
import { queryIdentity, ROLI, LUMI_KEYS, UpdateError } from "./protocol.js";

export const DEFAULT_PORT = "LUMI Keys BLOCK";

// MIDI access with SysEx; an UpdateError says what to do when there is none.
export async function openMidi() {
  if (!window.isSecureContext) {
    throw new UpdateError("Open this page from https:// or http://localhost; browsers allow MIDI only there.");
  }
  if (!navigator.requestMIDIAccess) throw new UpdateError("This browser has no Web MIDI. Use Chrome or Edge.");
  try {
    return await navigator.requestMIDIAccess({ sysex: true });
  } catch (error) {
    throw new UpdateError(`MIDI access was refused (${error.name}). Allow it in the site settings and reload.`);
  }
}

// Names with their connected inputs and outputs.
export function midiPorts(access) {
  const names = new Map();
  const add = (port, side) => {
    if (port.state !== "connected") return;
    if (!names.has(port.name)) names.set(port.name, { inputs: [], outputs: [] });
    names.get(port.name)[side].push(port);
  };
  for (const port of access.inputs.values()) add(port, "inputs");
  for (const port of access.outputs.values()) add(port, "outputs");
  return names;
}

// The one input and one output with this name, or null.
export function findPort(access, name) {
  const found = midiPorts(access).get(name);
  if (!found || found.inputs.length !== 1 || found.outputs.length !== 1) return null;
  return { input: found.inputs[0], output: found.outputs[0] };
}

// The <select> lists the names with an input and an output; it keeps its choice, else takes
// the keyboard's usual name, else none.
export function listPorts(access, select) {
  const previous = select.value;
  const names = [...midiPorts(access)].filter(([, p]) => p.inputs.length && p.outputs.length).map(([name]) => name).sort();
  select.replaceChildren(...names.map((name) => new Option(name, name)));
  if (names.includes(previous)) select.value = previous;
  else if (names.includes(DEFAULT_PORT)) select.value = DEFAULT_PORT;
  else select.selectedIndex = -1;
}

// Whole SysEx messages, queued until receive() asks for them.
export class Inbox {
  constructor() {
    this.queue = [];
    this.waiter = null;
  }

  push(message) {
    if (this.waiter) {
      const waiter = this.waiter;
      this.waiter = null;
      waiter(message);
    } else {
      this.queue.push(message);
    }
  }

  receive(timeout) {
    if (this.queue.length) return Promise.resolve(this.queue.shift());
    return new Promise((resolve) => {
      const timer = setTimeout(() => { this.waiter = null; resolve(null); }, timeout);
      this.waiter = (message) => { clearTimeout(timer); resolve(message); };
    });
  }
}

export class MidiLink extends Inbox {
  constructor({ input, output }) {
    super();
    this.output = output;
    this.input = input;
    input.onmidimessage = (event) => {
      const data = event.data;
      if (data[0] === 0xf0 && data[data.length - 1] === 0xf7) this.push(new Uint8Array(data));
    };
  }

  async send(message) {
    this.output.send(message);
  }

  close() {
    this.input.onmidimessage = null;
  }
}

// The identity reply of a LUMI Keys, else an UpdateError; with optional, null when there is
// no reply at all (Bluetooth: a keyboard whose main processor does not run may stay silent).
export async function identify(link, log, optional = false) {
  const reply = await queryIdentity(link);
  if (!reply) {
    if (optional) return null;
    throw new UpdateError("The keyboard did not answer. Is it switched on and not connected over Bluetooth, "
      + "and are ROLI's apps and their driver stopped (see Before you start)?");
  }
  log(`Identity reply ${reply.raw}`);
  if (reply.manufacturer !== ROLI) throw new UpdateError("This is not a ROLI device. Nothing was sent.");
  if (reply.family !== LUMI_KEYS.family || reply.member !== LUMI_KEYS.member) {
    throw new UpdateError("This ROLI device is not a LUMI Keys. Nothing was sent.");
  }
  return reply;
}
