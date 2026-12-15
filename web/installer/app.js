// The page: the package chooser, a USB (Web MIDI) or Bluetooth (Web Bluetooth) link, the
// install flow of scripts/device_candidate.sh (identity, package, 49, the keyboard's absence,
// identity), and over USB the LittleFoot upload of scripts/littlefoot_upload.py --save.
// Nothing is sent before the user presses Check, Install or Load script, and only to the port
// or keyboard chosen.
import { decodePackage, queryIdentity, sendUpdate, compareNumbers, hex, RESTART, ROLI, LUMI_KEYS,
  PackageError, UpdateError, MIDI_SERVICE, MIDI_CHARACTERISTIC, BLE_PAYLOAD, blePackets,
  BleMidiReader } from "./protocol.js";
import { readPlan, uploadProgram, UploadError } from "./littlefoot.js";

const $ = (id) => document.getElementById(id);
const DEFAULT_PORT = "LUMI Keys BLOCK";
const USB_WAIT = 60; // seconds, as the scripts' --wait 60
// Over Bluetooth the return also needs the link re-established: the Mac notices the drop
// only after the link's supervision timeout, and reconnects once the keyboard advertises.
const BLE_WAIT = 90;
const BLE_NOT_GONE = 20; // seconds without a drop after which the restart counts as unseen
const BLE_CONNECT_TIMEOUT = 10000; // milliseconds per connection attempt
// Seconds away from USB below which the bootloader did not copy: 1.7 s was seen
// for a skip, 15 to 19 s for a copy.
const USB_SKIP_PASS = 5;
// Over Bluetooth, seconds from the restart command to the reconnection below which the
// bootloader did not copy. The drop is noticed only after the link's supervision timeout
// (at most 6 s on Apple's connection parameters), so the time away is not measured; a copy
// keeps the keyboard off Bluetooth for at least 15 s.
const BLE_SKIP_PASS = 10;
// The scripts, as littlefoot_compile --packets planned them (replacement/littlefoot).
const SCRIPTS = {
  v2: { plan: "programs/v2.packets.txt", name: "v2 script" },
  cubic: { plan: "programs/cubic.packets.txt", name: "original script" },
};
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const versionText = (numbers) => numbers.join(".");

let access = null; // MIDIAccess
let device = null; // BluetoothDevice
let pkg = null;
let busy = false;

const transport = () => document.querySelector("input[name=transport]:checked").value;

function setState(state, outcome = "") {
  document.body.dataset.state = state;
  document.body.dataset.outcome = outcome;
}

function log(text) {
  $("log").textContent += `${new Date().toLocaleTimeString()}  ${text}\n`;
  $("log").scrollTop = $("log").scrollHeight;
}

function say(text, kind = "info", where = "status") {
  $(where).textContent = text;
  $(where).dataset.kind = kind;
}

const sayScript = (text, kind = "info") => say(text, kind, "script-status");

function withTimeout(promise, ms, what) {
  let timer;
  return Promise.race([promise, new Promise((_, reject) => {
    timer = setTimeout(() => reject(new UpdateError(`${what} timed out`)), ms);
  })]).finally(() => clearTimeout(timer));
}

// Names with their connected inputs and outputs.
function ports() {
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
function findPort(name) {
  const found = ports().get(name);
  if (!found || found.inputs.length !== 1 || found.outputs.length !== 1) return null;
  return { input: found.inputs[0], output: found.outputs[0] };
}

function refreshPorts() {
  if (access === null) return updateButtons();
  const select = $("port");
  const previous = select.value;
  const names = [...ports()].filter(([, p]) => p.inputs.length && p.outputs.length).map(([name]) => name).sort();
  select.replaceChildren(...names.map((name) => new Option(name, name)));
  if (names.includes(previous)) select.value = previous;
  else if (names.includes(DEFAULT_PORT)) select.value = DEFAULT_PORT;
  else select.selectedIndex = -1;
  updateButtons();
}

function linkReady() {
  return transport() === "usb" ? access !== null && $("port").value !== "" : device !== null;
}

function updateButtons() {
  const usb = transport() === "usb";
  document.body.dataset.transport = usb ? "usb" : "bluetooth";
  $("usb-panel").hidden = !usb;
  $("bluetooth-panel").hidden = usb;
  for (const radio of document.querySelectorAll("input[name=transport]")) radio.disabled = busy;
  $("connect").disabled = busy;
  $("port").disabled = busy || access === null;
  $("find").disabled = busy;
  $("package").disabled = busy;
  $("check").disabled = busy || !linkReady();
  $("install").disabled = busy || !linkReady() || pkg === null;
  for (const radio of document.querySelectorAll("input[name=script]")) radio.disabled = busy;
  $("load-script").disabled = busy || !usb || !linkReady();
}

// Whole SysEx messages, queued until receive() asks for them.
class Inbox {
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

class MidiLink extends Inbox {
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

class BleLink extends Inbox {
  constructor(characteristic) {
    super();
    this.characteristic = characteristic;
    this.reader = new BleMidiReader();
    this.listener = (event) => {
      const value = event.target.value;
      const packet = new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
      for (const message of this.reader.feed(packet)) this.push(message);
    };
    characteristic.addEventListener("characteristicvaluechanged", this.listener);
  }

  async send(message) {
    for (const packet of blePackets(message, Math.round(performance.now()) & 0x1fff, BLE_PAYLOAD)) {
      await this.characteristic.writeValueWithoutResponse(packet);
    }
  }

  close() {
    this.characteristic.removeEventListener("characteristicvaluechanged", this.listener);
  }
}

// USB: the port chosen in the list. The time away is watched on the port list.
function usbTarget() {
  const name = $("port").value;
  return {
    wait: USB_WAIT,
    skipped: (gone, back) => gone !== null && back !== null && back - gone < USB_SKIP_PASS,
    identityOptional: false,
    linkDropped: () => false,
    open() {
      const port = findPort(name);
      if (!port) {
        throw new UpdateError(`Need exactly one MIDI input and one output named "${name}". Plug in one keyboard only.`);
      }
      return new MidiLink(port);
    },
    watchRestart: () => watchUsbRestart(name, USB_WAIT),
    away: "The keyboard leaves USB for up to 20 seconds while it copies the firmware.",
    notBack: `The keyboard did not come back on USB within ${USB_WAIT} seconds. Leave it plugged in and switched on for another minute.`,
  };
}

// Connects if needed; the characteristic, with notifications on.
async function bleConnect() {
  if (!device.gatt.connected) {
    try {
      await withTimeout(device.gatt.connect(), BLE_CONNECT_TIMEOUT, "Connecting");
    } catch (error) {
      device.gatt.disconnect();
      throw error;
    }
  }
  const service = await device.gatt.getPrimaryService(MIDI_SERVICE);
  const characteristic = await service.getCharacteristic(MIDI_CHARACTERISTIC);
  await characteristic.startNotifications();
  return characteristic;
}

// Bluetooth: the keyboard picked in Chrome's list. The link drops when the keyboard's
// Bluetooth chip resets, so its return is a reconnection. A keyboard whose main processor
// is silent may not report its identity; the user then decides whether to send.
function bleTarget() {
  return {
    wait: BLE_WAIT,
    skipped: (gone, back) => back !== null && back < BLE_SKIP_PASS,
    identityOptional: true,
    linkDropped: () => !device.gatt.connected,
    open: async () => new BleLink(await bleConnect()),
    watchRestart: () => watchBleRestart(BLE_WAIT),
    away: "The Bluetooth link drops for up to 20 seconds while the keyboard copies the firmware; the page reconnects by itself.",
    notBack: `The keyboard did not reconnect over Bluetooth within ${BLE_WAIT} seconds. Leave it switched on for another minute, then press Check keyboard.`,
  };
}

async function identify(link, optional = false) {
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

async function connectUsb() {
  if (!window.isSecureContext) {
    say("Open this page from https:// or http://localhost; browsers allow MIDI only there.", "error");
    return;
  }
  if (!navigator.requestMIDIAccess) {
    say("This browser has no Web MIDI. Use Chrome or Edge.", "error");
    return;
  }
  try {
    access = await navigator.requestMIDIAccess({ sysex: true });
  } catch (error) {
    say(`MIDI access was refused (${error.name}). Allow it in the site settings and reload.`, "error");
    return;
  }
  access.addEventListener("statechange", () => { if (!busy) refreshPorts(); });
  $("connect").hidden = true;
  $("connected").hidden = false;
  refreshPorts();
  say(ports().has(DEFAULT_PORT) ? "Keyboard found." : `No port named "${DEFAULT_PORT}". Plug the keyboard in and switch it on.`);
}

async function findKeyboard() {
  if (!window.isSecureContext) {
    say("Open this page from https:// or http://localhost; browsers allow Bluetooth only there.", "error");
    return;
  }
  if (!navigator.bluetooth) {
    say("This browser has no Web Bluetooth. Use Chrome or Edge on macOS, Windows, ChromeOS or Android.", "error");
    return;
  }
  let chosen;
  try {
    chosen = await navigator.bluetooth.requestDevice({ filters: [{ services: [MIDI_SERVICE] }] });
  } catch (error) {
    if (error.name === "NotFoundError" && /cancel/i.test(error.message)) {
      say("No keyboard was chosen. If it was not in the list: is it switched on, and not connected over Bluetooth to anything else?");
    } else {
      say(`Bluetooth: ${error.message} On a Mac, Chrome needs Bluetooth access: System Settings, Privacy & Security, Bluetooth.`, "error");
    }
    return;
  }
  if (device && device !== chosen && device.gatt.connected) device.gatt.disconnect();
  device = chosen;
  $("ble-name").textContent = device.name || "(no name)";
  busy = true;
  updateButtons();
  try {
    say(`Connecting to ${device.name || "the keyboard"}…`);
    await bleConnect();
    log(`Bluetooth: connected to ${device.name}`);
    say(`Connected over Bluetooth to ${device.name}. Leave the keyboard switched on.`, "ok");
  } catch (error) {
    log(`Bluetooth: could not connect to ${device.name}: ${error.message}`);
    say(`Could not connect to ${device.name}: ${error.message}. Press Find keyboard to try again.`, "error");
  } finally {
    busy = false;
    updateButtons();
  }
}

async function sha256(bytes) {
  return hex(new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))).replace(/ /g, "");
}

async function choosePackage() {
  pkg = null;
  $("package-info").hidden = true;
  updateButtons();
  const file = $("package").files[0];
  if (!file) return;
  const blob = new Uint8Array(await file.arrayBuffer());
  try {
    const decoded = decodePackage(blob);
    const fileHash = await sha256(blob);
    const imageHash = await sha256(decoded.image);
    $("info-version").textContent = `${decoded.versionLine} (the keyboard reads ${versionText(decoded.version.numbers)})`;
    $("info-image").textContent = `${decoded.image.length.toLocaleString("en")} bytes, SHA-256 ${imageHash}`;
    $("info-file").textContent = `${file.name}, ${decoded.messages.length.toLocaleString("en")} messages, SHA-256 ${fileHash}`;
    $("package-info").hidden = false;
    pkg = { ...decoded, name: file.name };
    log(`Package ${file.name}: version line ${decoded.versionLine}, ${decoded.messages.length} messages, file SHA-256 ${fileHash}`);
    say("Package checked: it updates the keyboard's main processor (STM32) only.");
  } catch (error) {
    if (!(error instanceof PackageError)) throw error;
    say(`This file cannot be installed: ${error.message}.`, "error");
    log(`Refused ${file.name}: ${error.message}`);
  }
  updateButtons();
}

async function check() {
  busy = true;
  updateButtons();
  setState("checking");
  const target = transport() === "usb" ? usbTarget() : bleTarget();
  let link = null;
  try {
    link = await target.open();
    const reply = await identify(link, target.identityOptional);
    if (reply) {
      say(`LUMI Keys found; it reports version ${versionText(reply.version)}.`, "ok");
      setState("idle", "checked");
    } else {
      log("No identity reply over Bluetooth.");
      say("Connected, but the keyboard did not report its identity. That happens when its main processor "
        + "is not running, for example after a failed install. Install can still send a package.", "warn");
      setState("idle", "no-identity");
    }
  } catch (error) {
    say(error.message, "error");
    setState("idle", "check-failed");
  } finally {
    if (link) link.close();
    busy = false;
    updateButtons();
  }
}

// Seconds after the restart command until the port went and until it was back, each null if not seen.
function watchUsbRestart(name, seconds) {
  const start = performance.now();
  const elapsed = () => (performance.now() - start) / 1000;
  let gone = null;
  const onChange = (event) => {
    if (event.port.name === name && event.port.state === "disconnected" && gone === null) gone = elapsed();
  };
  access.addEventListener("statechange", onChange);
  return (async () => {
    try {
      while (elapsed() < seconds) {
        const here = findPort(name) !== null;
        if (!here && gone === null) gone = elapsed();
        if (here && gone !== null) return { gone, back: elapsed() };
        await sleep(50);
      }
      return { gone, back: null };
    } finally {
      access.removeEventListener("statechange", onChange);
    }
  })();
}

// The same for Bluetooth: until the link dropped, and until a reconnection succeeded.
function watchBleRestart(seconds) {
  const start = performance.now();
  const elapsed = () => (performance.now() - start) / 1000;
  let gone = null;
  const onGone = () => { if (gone === null) gone = elapsed(); };
  device.addEventListener("gattserverdisconnected", onGone);
  return (async () => {
    try {
      while (gone === null && device.gatt.connected && elapsed() < BLE_NOT_GONE) await sleep(50);
      if (gone === null && device.gatt.connected) return { gone: null, back: null };
      if (gone === null) gone = elapsed();
      while (elapsed() < seconds) {
        try {
          await withTimeout(device.gatt.connect(), Math.min(BLE_CONNECT_TIMEOUT, (seconds - elapsed()) * 1000), "Reconnecting");
          return { gone, back: elapsed() };
        } catch {
          device.gatt.disconnect();
          await sleep(500);
        }
      }
      return { gone, back: null };
    } finally {
      device.removeEventListener("gattserverdisconnected", onGone);
    }
  })();
}

async function identifyAfterRestart(target) {
  let last = null;
  for (let attempt = 1; attempt <= 3; attempt++) {
    let link = null;
    try {
      link = await target.open();
      const reply = await identify(link, target.identityOptional);
      if (reply) return reply;
      last = new UpdateError("The keyboard did not report its identity after the restart.");
    } catch (error) {
      last = error;
    } finally {
      if (link) link.close();
    }
    await sleep(1000);
  }
  if (last instanceof UpdateError) throw last;
  throw new UpdateError(`The keyboard came back, but the page could not ask it for its identity (${last.message}). `
    + "Press Check keyboard in a minute.");
}

const NO_IDENTITY_QUESTION = "The keyboard did not report its identity over Bluetooth. That happens when its "
  + "main processor is not running, for example after a failed install.\n\n"
  + "Send the package only if the device you picked in Chrome's list is your LUMI Keys. Send it anyway?";

async function install() {
  const target = transport() === "usb" ? usbTarget() : bleTarget();
  const total = pkg.messages.length;
  busy = true;
  updateButtons();
  setState("checking");
  $("progress").value = 0;
  $("progress").max = total;
  let link = null;
  let sending = false;
  try {
    link = await target.open();
    const before = await identify(link, target.identityOptional);
    if (before) {
      log(`Keyboard reports ${versionText(before.version)}; installing ${pkg.name}`);
    } else {
      log("No identity reply over Bluetooth.");
      if (!window.confirm(NO_IDENTITY_QUESTION)) {
        log("Not sent: no identity reply, and the user chose not to send.");
        say("Nothing was sent.");
        setState("idle", "cancelled");
        return;
      }
      log(`No identity reply; the user chose to send. Installing ${pkg.name}`);
    }
    setState("sending");
    say("Sending the firmware. Do not unplug or switch off the keyboard.");
    sending = true;
    await sendUpdate(link, pkg.messages, {
      progress: (index) => { $("progress").value = index; },
    });
    sending = false;
    log(`All ${total} messages acknowledged with status 0; the final CRC was accepted.`);
    const watch = target.watchRestart();
    try {
      await link.send(RESTART);
      log("Restart command sent.");
    } catch (error) {
      // After the final acknowledgement a keyboard may restart by itself (DEVICE_PROCEDURE.md,
      // Bluetooth backstop); its return is watched as after the command.
      if (!target.linkDropped()) throw error;
      log(`The link dropped before the restart command could be sent (${error.message}); the keyboard restarts by itself.`);
    }
    link.close();
    link = null;
    setState("restarting");
    say(`Restarting. ${target.away} When only the power LED is green, be patient and wait. `
      + "Do not unplug or switch it off.");
    const { gone, back } = await watch;
    if (gone === null) {
      log("The keyboard was not seen to leave after the restart command.");
    } else if (back === null) {
      log(`The keyboard left ${gone.toFixed(1)} s after the restart command and was not back within ${target.wait} s.`);
      throw new UpdateError(`${target.notBack} If it does not reappear, see "If something goes wrong" below.`);
    } else {
      log(`The keyboard left ${gone.toFixed(1)} s after the restart command and was back ${(back - gone).toFixed(1)} s later `
        + `(${back.toFixed(1)} s after the command).`);
    }
    await sleep(1000);
    const after = await identifyAfterRestart(target);
    const reported = versionText(after.version);
    const skipped = target.skipped(gone, back);
    if (compareNumbers(pkg.version.numbers, after.version) > 0) {
      say(`The transfer worked, but the keyboard still reports ${reported}, older than the package's `
        + `${pkg.versionLine}.` + (skipped
        ? " It was back within seconds: its bootloader found this firmware image already installed and did not copy it. "
          + "To change only the version label, install ROLI's stock package first, then this one."
        : ""), "warn");
      setState("done", skipped ? "skipped" : "version-not-taken");
    } else if (skipped) {
      say(`Done. The keyboard was back within seconds, so this firmware image was already installed; it reports ${reported}.`, "ok");
      setState("done", "skipped");
    } else {
      say(`Installed. The keyboard reports version ${reported}.`, "ok");
      setState("done", "installed");
    }
    log(`Finished: keyboard reports ${reported}.`);
  } catch (error) {
    if (sending) { // also a Bluetooth write that failed, e.g. on a dropped link
      log(`Aborted: ${error.message}`);
      say(`Aborted: ${error.message}. No restart was sent, so the keyboard still runs its firmware as before. `
        + (error.status === 1
          ? "Charge it while it stays switched on, then press Install again."
          : "Do not switch it off now; press Install to start again from the beginning. If it aborts three times, stop."),
      "error");
    } else if (!(error instanceof UpdateError)) {
      log(`Unexpected error: ${error.stack || error}`);
      say(`Unexpected error: ${error.message}`, "error");
    } else {
      log(error.message);
      say(error.message, "error");
    }
    setState("failed");
  } finally {
    if (link) link.close();
    busy = false;
    refreshPorts();
  }
}

// The chosen script, loaded and saved over USB as littlefoot_upload.py --save --send does:
// identity, topology (one keyboard), the upload, saveProgramAsDefault, endAPIMode.
async function loadScript() {
  const script = SCRIPTS[document.querySelector("input[name=script]:checked").value];
  busy = true;
  updateButtons();
  setState("loading");
  $("script-progress").value = 0;
  let link = null;
  try {
    const response = await fetch(script.plan);
    if (!response.ok) throw new UploadError(`the page could not read ${script.plan} (HTTP ${response.status})`);
    const groups = readPlan(await response.text());
    $("script-progress").max = groups.reduce((n, group) => n + group.length, 0);
    link = usbTarget().open();
    const reply = await identify(link);
    log(`Keyboard reports ${versionText(reply.version)}; loading the ${script.name} (${script.plan})`);
    sayScript(`Loading the ${script.name}. Do not unplug the keyboard.`);
    await uploadProgram(link, groups, {
      say: log,
      progress: (done) => { $("script-progress").value = done; },
    });
    await sleep(300); // as littlefoot_upload.py: let endAPIMode leave
    log("saveProgramAsDefault and endAPIMode sent: the keyboard stores the script.");
    sayScript(`The ${script.name} is loaded and stored. The keyboard runs it now and keeps it when switched off.`, "ok");
    setState("done", "script-loaded");
  } catch (error) {
    if (error instanceof UploadError) {
      log(`Script not loaded: ${error.message}`);
      sayScript(`Not loaded: ${error.message}. The keyboard keeps the script it had.`, "error");
    } else if (error instanceof UpdateError) {
      log(error.message);
      sayScript(error.message, "error");
    } else {
      log(`Unexpected error: ${error.stack || error}`);
      sayScript(`Unexpected error: ${error.message}`, "error");
    }
    setState("failed");
  } finally {
    if (link) link.close();
    busy = false;
    refreshPorts();
  }
}

window.addEventListener("beforeunload", (event) => {
  if (busy) event.preventDefault();
});
for (const radio of document.querySelectorAll("input[name=transport]")) radio.addEventListener("change", updateButtons);
$("connect").addEventListener("click", connectUsb);
$("find").addEventListener("click", findKeyboard);
$("package").addEventListener("change", choosePackage);
$("check").addEventListener("click", check);
$("install").addEventListener("click", install);
$("load-script").addEventListener("click", loadScript);
setState("idle");
updateButtons();
