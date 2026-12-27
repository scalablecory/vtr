// The page of Contour. A demo song (contour_demo.js), or the file that was chosen, is played by an
// <audio> element that nobody sees, through Contour in the browser's audio thread
// (contour/player.js). Workers (contour/worker.js) go through the whole file for the level that has
// room for every setting, and one does once more to save it. A demo song brings its level along
// (song/credits.toml). Nothing is sent, and nothing is kept when the page is left.
import { ROUNDS, levelAt, reaches, together } from "./contour/level.js";
import { Chart, NAMED, decibels, pitch } from "./contour_chart.js";
import { Demo } from "./contour_demo.js";
import { Measured } from "./contour_measured.js";

const $ = (id) => document.getElementById(id);
const knobs = { bass: $("bass"), treble: $("treble"), movement: $("movement") };
const MOVES = { hits: -1, still: 0, rings: 1 }; // the buttons under that knob
const calm = matchMedia("(prefers-reduced-motion: reduce)"); // for whom the picture stands still
const SLOWER = 48000; // the rate for a computer that is too slow for a higher one
const PLAY = "M3 1l11 7-11 7z", PAUSE = "M2 1h4v14H2zM10 1h4v14h-4z";

let file = null, form = null, chart = null;
let rooms = []; // of this file, for `levelAt`, as far as the worker has found them
let looking = [], saving = null; // the workers
let sound = null; // the player: { audio, context, node, volume, url }
let song = 0; // how many files there were: what was begun for an old one is dropped
let rest = 0; // the timer that puts the audio thread to sleep
let starts = false; // it is to play as soon as it can, and its level is known
let primed = null; // { audio, context }, begun by a press of the button, for a song that is to come

const turned = () => Object.fromEntries(Object.entries(knobs).map(([name, { value }]) => [name, Number(value)]));
// How far the song is turned down for that treble, whatever the bass, the movement and the switch
// are: { room }, or nothing as long as it is not known.
const level = () => (reaches(rooms, turned().treble) ? { room: levelAt(rooms, turned().treble) } : {});
const clock = (seconds) => {
  const whole = Math.floor(seconds), rest = String(whole % 60).padStart(2, "0");
  return whole < 3600 ? `${Math.floor(whole / 60)}:${rest}`
    : `${Math.floor(whole / 3600)}:${String(Math.floor(whole / 60) % 60).padStart(2, "0")}:${rest}`;
};

// ---- the knobs and the picture

function label() {
  const now = turned();
  if (!chart) return;
  chart.set({ rate: form?.rate ?? 44100, ...now });
  const heard = voice(), top = (at) => (at ? `${decibels(at.db)} dB at ${pitch(at.hz)}` : "none");
  const words = { bass: top(heard === "boost" ? chart.stands : chart.top), treble: top(chart.high), movement: moves(now) };
  for (const [name, knob] of Object.entries(knobs)) {
    const says = heard === "original" ? "off" : words[name];
    $(`${name}-says`).textContent = says;
    knob.setAttribute("aria-valuetext", says);
  }
  for (const [name, bass] of Object.entries(NAMED)) $(name).setAttribute("aria-pressed", bass === now.bass);
  for (const [name, movement] of Object.entries(MOVES)) $(name).setAttribute("aria-pressed", movement === now.movement);
}
function moves({ bass, movement }) {
  if (movement === 0) return "still";
  if (voice() === "boost") return "only with Contour";
  if (bass === 0) return "no bass to move";
  return `${Math.round(Math.abs(movement) * 100)} %, deeper as it ${movement < 0 ? "hits" : "rings"}`;
}
function turn() {
  label();
  sound?.node.port.postMessage({ ...turned(), ...level() });
  $("saved").textContent = "";
}
function turnTo(name, value) {
  knobs[name].value = value;
  turn();
}
const isPlaying = () => sound !== null && !sound.audio.paused && !sound.audio.ended;
// The picture goes with what is heard, and stands where the knob was set when that is not Contour.
function follow(place) {
  chart.move(isPlaying() && voice() === "contour" && !calm.matches ? place : 0);
}

// ---- the player

function silence() {
  if (!sound) return;
  const { audio, context, url } = sound;
  sound = null;
  audio.pause();
  audio.removeAttribute("src");
  URL.revokeObjectURL(url);
  context.close();
}
// No player for this file, and why. It can still be saved.
function quiet(words) {
  silence();
  starts = false;
  demo.there(false);
  for (const id of ["player", "refused"]) $(id).hidden = true;
  $("silent").textContent = `${words} You can still save it.`;
  $("silent").hidden = false;
}
// A computer that is too slow for the song at its own rate plays it at a lower one, from where it was.
function slower() {
  const { audio, context } = sound, from = { at: audio.currentTime, plays: !audio.paused };
  if (context.sampleRate <= SLOWER) return quiet("This computer is too slow to play it here.");
  silence();
  begin(SLOWER, from);
}
function begin(rate, from) {
  const number = song;
  connect(number, rate, from).catch((error) => {
    if (number !== song) return;
    console.error(error);
    quiet("The player did not start.");
  });
}
// Plays with Contour, at `rate` samples a second.
async function connect(number, rate, { at, plays } = { at: 0, plays: false }) {
  if (!globalThis.AudioContext || !("audioWorklet" in AudioContext.prototype))
    return quiet("This browser cannot play it here.");
  const ready = primed?.context.sampleRate === rate ? primed : null;
  if (primed && !ready) primed.context.close();
  primed = null;
  const audio = ready?.audio ?? new Audio(), url = URL.createObjectURL(file);
  audio.preload = "auto";
  audio.onerror = () => {
    if (number === song) quiet("Your browser does not play this kind of WAV file.");
  };
  let context;
  try {
    context = ready?.context ?? new AudioContext({ sampleRate: rate });
  } catch { // a rate that this browser does not take: it changes the song's to its own
    context = new AudioContext();
  }
  const channels = Math.min(form.channels, 2); // more are heard as two
  const [bytes] = await Promise.all([
    fetch("contour/contour_live.wasm").then((answer) => answer.arrayBuffer()),
    context.audioWorklet.addModule("contour/player.js"),
  ]);
  if (number !== song) return context.close();
  const node = new AudioWorkletNode(context, "contour", {
    channelCount: channels, channelCountMode: "explicit", outputChannelCount: [channels],
    processorOptions: { bytes, voice: voice(), level: kind(), ...turned() },
  });
  const volume = new GainNode(context, { gain: loudness() });
  context.createMediaElementSource(audio).connect(node).connect(volume).connect(context.destination);
  node.port.onmessage = ({ data }) => {
    if (number !== song) return;
    if (data.failed) {
      console.error(data.failed);
      quiet("Something went wrong in the player that is not your file's fault.");
    } else if (data.slow) slower();
    else if (data.place !== undefined) follow(data.place);
  };
  audio.onplay = audio.onpause = audio.onended = playing;
  audio.ontimeupdate = audio.onloadedmetadata = place;
  sound = { audio, context, node, volume, url };
  audio.src = url;
  $("player").hidden = false;
  playing();
  node.port.postMessage(level());
  demo.there(true);
  if (at > 0) audio.currentTime = at;
  if (plays) return go();
  start();
}
async function go() {
  const { audio, context } = sound;
  clearTimeout(rest);
  await context.resume();
  await audio.play().catch(() => {}); // it was paused again at once
}
// Plays the demo song once there is a player for it, which was told its level first.
function start() {
  if (!starts) return;
  starts = false;
  go();
}
// Browsers let a page play only what a press of a key or a button begins. The song comes a moment
// after it, so what will play it begins now, with nothing.
function prime(rate) {
  primed?.context.close();
  primed = null;
  try {
    primed = { audio: new Audio(), context: new AudioContext({ sampleRate: rate }) };
  } catch {
    return; // `connect` has an answer for each browser that cannot
  }
  primed.audio.play().catch(() => {}); // it has no song yet
  primed.audio.pause(); // or it would begin by itself once it has one
  primed.context.resume();
}
const loudness = () => Number($("volume").value) ** 2; // as loud as it looks
function playing() {
  $("sign").setAttribute("d", isPlaying() ? PAUSE : PLAY);
  $("play-says").textContent = isPlaying() ? "Pause" : "Play";
  clearTimeout(rest);
  if (isPlaying()) return;
  chart.move(0);
  // After two seconds of a pause the loud level begins anew (contour/player.js), which it does awake.
  if (sound) rest = setTimeout(() => sound?.context.suspend(), 2500);
}
// What is heard, as player.js names it.
const voice = () => document.querySelector('input[name="voice"]:checked').value;
const KEPT = { original: "Nothing to save while it is off", boost: "Save it with the simple boost", contour: "Save it with Contour" };
function speak() {
  const now = voice();
  chart?.show(now);
  if (now !== "contour") chart?.move(0);
  label();
  sound?.node.port.postMessage({ voice: now });
  $("save").textContent = KEPT[now];
  $("save").disabled = now === "original" || !form;
  $("saved").textContent = "";
}
// How it gets its room, as player.js names it: "steady", which `level` is for, or "loud".
const kind = () => document.querySelector('input[name="level"]:checked').value;
function place() {
  if (!sound || !Number.isFinite(sound.audio.duration)) return;
  const { currentTime, duration } = sound.audio, slider = $("place");
  slider.max = duration;
  slider.step = duration > 30 ? 1 : 0.1;
  slider.value = currentTime;
  $("time").textContent = `${clock(currentTime)} / ${clock(duration)}`;
  slider.setAttribute("aria-valuetext", `${clock(currentTime)} of ${clock(duration)}`);
}

// ---- the workers

function work(task, answer) {
  const worker = new Worker("contour/worker.js", { type: "module" });
  worker.onerror = () => broken("the worker did not start");
  worker.onmessage = ({ data }) => {
    if (data.refused && worker === saving) { // the song goes on
      stop();
      $("saved").textContent = data.refused;
    } else if (data.refused) refuse(data.refused);
    else if (data.failed) broken(data.failed);
    else answer(data);
  };
  worker.postMessage({ file, ...task });
  return worker;
}
function refuse(words) {
  leave();
  demo.chosen(null);
  $("refused").textContent = words;
  $("refused").hidden = false;
}
function broken(why) {
  console.error(why);
  refuse("Something went wrong that is not your file's fault. Load the page again.");
}
function known(found) {
  form = found;
  const channels = { 1: "mono", 2: "stereo" }[form.channels] ?? `${form.channels} channels, played as 2`;
  $("form").textContent = `${clock(form.seconds)}, ${channels}, ${form.rate.toLocaleString("en")} Hz`;
  label();
  $("save").disabled = voice() === "original";
  begin(form.rate);
}
// What the file is, and how far it is turned down: `carried`, or as the workers find it, each in
// its own round.
function look(carried) {
  const found = Array.from({ length: ROUNDS }, () => []);
  looking = (carried ? [{}] : found.map((_, round) => ({ round }))).map((task) => work(task, (data) => {
    if (data.form && !form) {
      known(data.form);
      if (carried) leaves(carried);
    }
    if (!data.rooms) return;
    found[task.round] = data.rooms;
    if (together(found).length > rooms.length) leaves(together(found));
  }));
}
function leaves(room) {
  rooms = room;
  if (reaches(rooms, 1)) looked();
  $("quieter").hidden = rooms[0] === 0;
  $("softer").hidden = rooms.at(-1) === rooms[0]; // what the treble needs beyond that
  sound?.node.port.postMessage(level());
}
function looked() {
  for (const each of looking) each.terminate();
  looking = [];
}
function save() {
  const begun = performance.now(), now = voice();
  const name = `${file.name.replace(/\.wave?$/i, "")}-${now === "boost" ? "simple-boost" : "contour"}.wav`;
  $("progress").value = 0;
  $("far").textContent = "";
  $("saved").textContent = "";
  $("working").hidden = false;
  $("save").hidden = true;
  $("stop").focus();
  saving = work({ save: { ...turned(), voice: now }, ...level() }, (data) => {
    if (data.result) return finish(data, name);
    if (data.done === undefined) return;
    const left = (performance.now() - begun) / data.done * (1 - data.done) / 1000;
    $("progress").value = data.done;
    $("far").textContent = `${Math.floor(data.done * 100)} %${left > 10 ? `, about ${clock(left)} left` : ""}`;
  });
}
function stop() {
  saving?.terminate();
  saving = null;
  const moves = $("working").contains(document.activeElement);
  $("working").hidden = true;
  $("save").hidden = false;
  if (moves) ($("save").disabled ? document.querySelector('input[name="voice"]:checked') : $("save")).focus();
}
let result = null; // the address of the last one
function finish(made, name) {
  stop();
  if (result) URL.revokeObjectURL(result);
  result = URL.createObjectURL(made.result);
  const link = Object.assign(document.createElement("a"), { href: result, download: name, textContent: name });
  const [unit, one] = made.result.size < 1e6 ? ["KB", 1e3] : ["MB", 1e6];
  $("saved").replaceChildren("Saved as ", link, `, ${(made.result.size / one).toLocaleString("en", { maximumFractionDigits: 1 })} ${unit}, ${form.bits} bits`
    + (made.turned < 0 ? `, ${kind() === "loud" ? "at the steady level" : "as loud as you hear it here"}: ${(-made.turned).toFixed(1)} dB below the file.` : "."));
  link.click();
}

// ---- a file

function leave() {
  song += 1;
  looked();
  stop();
  silence();
  file = form = null;
  rooms = [];
  starts = false;
  for (const id of ["player", "silent", "refused", "now", "softer"]) $(id).hidden = true;
  $("save").disabled = true;
  $("quieter").hidden = false;
  for (const id of ["saved", "form"]) $(id).textContent = "";
}
// `carried`: it is a demo song, whose button was pressed, with its rooms. The credits say what it is.
function take(chosen, carried) {
  leave();
  file = chosen;
  starts = carried !== undefined;
  demo.chosen(file);
  $("name").textContent = file.name;
  $("now").hidden = starts;
  look(carried);
}
function choose(chosen) {
  if (!chosen) return;
  primed?.context.close();
  primed = null;
  take(chosen);
}

// ---- what a person does

const demo = new Demo({
  primes: prime,
  pauses() {
    starts = false;
    sound?.audio.pause();
  },
  takes: take,
});
$("file").addEventListener("change", ({ target }) => {
  choose(target.files[0]);
  target.value = ""; // so that the same file can be chosen again
});
for (const knob of Object.values(knobs)) knob.addEventListener("input", turn);
for (const [name, bass] of Object.entries(NAMED)) $(name).addEventListener("click", () => turnTo("bass", bass));
for (const [name, movement] of Object.entries(MOVES)) $(name).addEventListener("click", () => turnTo("movement", movement));
$("knobs").addEventListener("submit", (event) => event.preventDefault());
$("play").addEventListener("click", () => {
  if (!sound) return;
  starts = false; // from here on it is the visitor who says
  if (sound.audio.paused) go();
  else sound.audio.pause();
});
$("switch").addEventListener("change", speak);
$("level").addEventListener("change", () => {
  sound?.node.port.postMessage({ level: kind() });
  $("saved").textContent = "";
});
$("place").addEventListener("input", () => {
  if (!sound) return;
  sound.audio.currentTime = Number($("place").value);
  place();
});
$("volume").addEventListener("input", () => {
  $("volume").setAttribute("aria-valuetext", `${Math.round($("volume").value * 100)} %`);
  sound?.volume.gain.setTargetAtTime(loudness(), sound.context.currentTime, 0.02);
});
$("save").addEventListener("click", save);
$("stop").addEventListener("click", stop);
const holds = ({ dataTransfer }) => dataTransfer.types.includes("Files");
for (const [name, over] of [["dragenter", true], ["dragover", true], ["dragleave", false], ["drop", false]]) {
  addEventListener(name, (event) => {
    if (!holds(event)) return;
    event.preventDefault(); // or the browser would open the file
    $("drop").classList.toggle("over", over);
    if (name === "drop") choose(event.dataTransfer.files[0]);
  });
}

// Whether the worker can be started: one that loads modules, and WebAssembly.
function runsHere() {
  let modules = false;
  try {
    new Worker("contour/worker.js", { get type() { modules = true; return "module"; } }).terminate();
  } catch {
    return false;
  }
  return modules && typeof WebAssembly === "object";
}
if (runsHere()) {
  Promise.all([Chart.load((bass) => turnTo("bass", bass)), Measured.load()]).then(([made]) => {
    chart = made;
    for (const id of ["tool", "evidence"]) $(id).hidden = false;
    speak(); // a browser may keep the switch as it was when the page is loaded again
  }, (error) => {
    console.error(error);
    $("none").hidden = false;
  });
} else $("none").hidden = false;
