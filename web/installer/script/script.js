// The script loader: our LittleFoot script for stock behaviour, loaded and saved over USB as
// scripts/littlefoot_upload.py PLAN --save --send does: identity, topology (one keyboard), the
// upload, saveProgramAsDefault, endAPIMode. The identity reply's version must be firmware the
// script is for (littlefoot.js, scriptFirmware) before anything else is sent. Nothing is sent
// before the user presses Load script, and only to the port chosen.
import { UpdateError } from "../protocol.js";
import { readPlan, uploadProgram, UploadError, scriptFirmware } from "../littlefoot.js";
import { DEFAULT_PORT, openMidi, midiPorts, findPort, listPorts, MidiLink, identify } from "../midi.js";

const $ = (id) => document.getElementById(id);
// replacement/littlefoot/CustomRoliPianoM.cubic.littlefoot, as littlefoot_compile --packets
// planned it; resolved against this module, as scripts/check_site.py resolves it.
const PLAN = new URL("../programs/cubic.packets.txt", import.meta.url);
const PLAN_NAME = PLAN.pathname.split("/").slice(-2).join("/"); // for the log: programs/cubic.packets.txt
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
const versionText = (numbers) => numbers.join(".");
// What the page says when the keyboard's firmware is not one the script is for.
const NOT_FOR = {
  "no-scripts": (version) => `The keyboard reports firmware ${version}: c2.2.0-inofficial or later, which runs no `
    + "LittleFoot script. It has these settings built in (see New behaviour). To use this script, install "
    + "c1.4.0-inofficial first. Nothing was sent.",
  "own-velocity": (version) => `The keyboard reports firmware ${version}: c2.0.0 or c2.1.0-inofficial, which shape `
    + "the velocity themselves, so the script would not play as on stock. Install c1.4.0-inofficial first, or "
    + "c2.2.0-inofficial, which has these settings built in. Nothing was sent.",
};

let access = null; // MIDIAccess
let busy = false;

function setState(state, outcome = "") {
  document.body.dataset.state = state;
  document.body.dataset.outcome = outcome;
}

function log(text) {
  $("log").textContent += `${new Date().toLocaleTimeString()}  ${text}\n`;
  $("log").scrollTop = $("log").scrollHeight;
}

function say(text, kind = "info") {
  $("status").textContent = text;
  $("status").dataset.kind = kind;
}

function updateButtons() {
  $("connect").disabled = busy;
  $("port").disabled = busy || access === null;
  $("load-script").disabled = busy || access === null || $("port").value === "";
}

function refreshPorts() {
  if (access !== null) listPorts(access, $("port"));
  updateButtons();
}

async function connectUsb() {
  try {
    access = await openMidi();
  } catch (error) {
    say(error.message, "error");
    return;
  }
  access.addEventListener("statechange", () => { if (!busy) refreshPorts(); });
  $("connect").hidden = true;
  $("connected").hidden = false;
  refreshPorts();
  say(midiPorts(access).has(DEFAULT_PORT) ? "Keyboard found." : `No port named "${DEFAULT_PORT}". Plug the keyboard in and switch it on.`);
}

async function loadScript() {
  busy = true;
  updateButtons();
  setState("loading");
  $("progress").value = 0;
  let link = null;
  try {
    const response = await fetch(PLAN);
    if (!response.ok) throw new UploadError(`the page could not read ${PLAN_NAME} (HTTP ${response.status})`);
    const groups = readPlan(await response.text());
    $("progress").max = groups.reduce((n, group) => n + group.length, 0);
    const name = $("port").value;
    const port = findPort(access, name);
    if (!port) throw new UpdateError(`Need exactly one MIDI input and one output named "${name}". Plug in one keyboard only.`);
    link = new MidiLink(port);
    const reply = await identify(link, log);
    const version = versionText(reply.version);
    const fit = scriptFirmware(reply.version);
    if (fit !== "fits") {
      log(`Keyboard reports ${version}; the script is not for this firmware (${fit}), nothing loaded.`);
      say(NOT_FOR[fit](version), "error");
      setState("failed", "wrong-firmware");
      return;
    }
    log(`Keyboard reports ${version}; loading the script (${PLAN_NAME})`);
    say("Loading the script. Do not unplug the keyboard.");
    await uploadProgram(link, groups, {
      say: log,
      progress: (done) => { $("progress").value = done; },
    });
    await sleep(300); // as littlefoot_upload.py: let endAPIMode leave
    log("saveProgramAsDefault and endAPIMode sent: the keyboard stores the script.");
    say("The script is loaded and stored. The keyboard runs it now and keeps it when switched off.", "ok");
    setState("done", "script-loaded");
  } catch (error) {
    if (error instanceof UploadError) {
      log(`Script not loaded: ${error.message}`);
      say(`Not loaded: ${error.message}. The keyboard keeps the program it had.`, "error");
    } else if (error instanceof UpdateError) {
      log(error.message);
      say(error.message, "error");
    } else {
      log(`Unexpected error: ${error.stack || error}`);
      say(`Unexpected error: ${error.message}`, "error");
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
$("connect").addEventListener("click", connectUsb);
$("port").addEventListener("change", updateButtons);
$("load-script").addEventListener("click", loadScript);
setState("idle");
updateButtons();
