// The page of Contour. The chosen file is played by an <audio> element that nobody sees, through
// Contour in the browser's audio thread (contour/player.js). The page has a player of its own, since
// the element's volume comes before Contour: turned down there, a loud song would be a soft one to
// "hold". A worker (contour/worker.js) goes through the whole file, once for the highest samples and
// once more to save it. Nothing is sent, and nothing is kept when the page is left.
import { Chart, decibels } from "./contour_chart.js";
import { Lift, Travel } from "./contour_pictures.js";

const $ = (id) => document.getElementById(id);
const knobs = { strength: $("strength"), bass: $("bass"), treble: $("treble"), hold: $("hold") };
const REST = 300; // milliseconds after the last turn of a knob
const SLOWER = 48000; // the rate for a computer that is too slow for a higher one
const PLAY = "M3 1l11 7-11 7z", PAUSE = "M2 1h4v14H2zM10 1h4v14h-4z";

let file = null, form = null, chart = null, travel = null, lift = null;
let peaks = new Map(); // of this file, what the worker found, by the knobs as a text
let looking = null, waiting = 0, saving = null; // the two workers, and the timer before the first
let sound = null; // the player: { audio, context, node, volume, url }
let song = 0; // how many files there were: what was begun for an old one is dropped
let rest = 0; // the timer that puts the audio thread to sleep

const turned = () => ({
  strength: Number(knobs.strength.value), bass: Number(knobs.bass.value),
  treble: Number(knobs.treble.value), hold: knobs.hold.checked,
});
const key = () => JSON.stringify(turned());
const clock = (seconds) => {
  const whole = Math.floor(seconds), rest = String(whole % 60).padStart(2, "0");
  return whole < 3600 ? `${Math.floor(whole / 60)}:${rest}`
    : `${Math.floor(whole / 3600)}:${String(Math.floor(whole / 60) % 60).padStart(2, "0")}:${rest}`;
};

// ---- the knobs and the chart

function label() {
  const now = turned(), rate = form?.rate ?? 44100, high = Math.min(16, 0.4 * rate / 1000);
  const says = {
    strength: `${Math.round(now.strength * 100)} %`,
    bass: `${decibels(now.bass)} dB at 60 Hz`,
    treble: `${decibels(now.treble)} dB at ${Number(high.toFixed(1))} kHz`,
  };
  for (const [name, words] of Object.entries(says)) {
    $(`${name}-says`).textContent = words;
    knobs[name].setAttribute("aria-valuetext", words);
  }
  for (const picture of [chart, travel, lift]) picture?.set({ rate, ...now });
  $("turn").value = now.bass; // the same knob, under the picture
  $("turn-says").textContent = says.bass;
  $("turn").setAttribute("aria-valuetext", says.bass);
  if (!now.hold || !$("held").textContent) held(0);
}
function turnBass(db) {
  knobs.bass.value = db;
  turn();
}
function held(db) {
  chart?.hold(db);
  $("held").textContent = !knobs.hold.checked ? ""
    : sound && !sound.audio.paused ? `Held back by ${Math.abs(db).toFixed(1)} dB now` : "Play the song to see it at work";
}
function turn() {
  label();
  if (!file) return;
  sound?.node.port.postMessage(turned());
  $("saved").textContent = "";
  clearTimeout(waiting);
  looking?.terminate();
  looking = null;
  if (peaks.has(key())) makeRoom();
  else waiting = setTimeout(look, REST);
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
  $("player").hidden = true;
  $("silent").textContent = `${words} You can still save it with Contour.`;
  $("silent").hidden = false;
}
// A computer that is too slow for the song at its own rate plays it at a lower one, from where it was.
function slower() {
  const { audio, context } = sound, from = { at: audio.currentTime, plays: !audio.paused };
  if (context.sampleRate <= SLOWER) return quiet("This computer is too slow to play it with Contour.");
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
    return quiet("This browser cannot play it with Contour.");
  const audio = new Audio(), url = URL.createObjectURL(file);
  audio.preload = "auto";
  audio.onerror = () => {
    if (number === song) quiet("Your browser does not play this kind of WAV file.");
  };
  let context;
  try {
    context = new AudioContext({ sampleRate: rate });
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
    processorOptions: { bytes, voice: voice(), ...turned() },
  });
  const volume = new GainNode(context, { gain: loudness() });
  context.createMediaElementSource(audio).connect(node).connect(volume).connect(context.destination);
  node.port.onmessage = ({ data }) => {
    if (number !== song) return;
    if (data.failed) {
      console.error(data.failed);
      quiet("Something went wrong in the player that is not your file's fault.");
    } else if (data.slow) slower();
    else {
      if (knobs.hold.checked) held(data.held);
      level(data.room);
      if (!audio.paused) lift?.now(data);
    }
  };
  audio.onplay = audio.onpause = audio.onended = playing;
  audio.ontimeupdate = audio.onloadedmetadata = place;
  sound = { audio, context, node, volume, url };
  audio.src = url;
  $("player").hidden = false;
  level(0);
  playing();
  makeRoom();
  if (at > 0) audio.currentTime = at;
  if (!plays) return;
  await context.resume();
  await audio.play().catch(() => {}); // it was paused again at once
}
const loudness = () => Number($("volume").value) ** 2; // as loud as it looks
function playing() {
  const plays = sound && !sound.audio.paused && !sound.audio.ended;
  $("sign").setAttribute("d", plays ? PAUSE : PLAY);
  $("play-says").textContent = plays ? "Pause" : "Play";
  clearTimeout(rest);
  if (sound && !plays) rest = setTimeout(() => sound?.context.suspend(), 500);
  if (plays) return;
  held(0);
  lift?.now(null);
}
// What is heard, as player.js names it.
const voice = () => ($("plain").checked ? "boost" : $("with").checked ? "contour" : "original");
function speak() {
  chart?.beside($("plain").checked);
  sound?.node.port.postMessage({ voice: voice() });
}
function place() {
  if (!sound || !Number.isFinite(sound.audio.duration)) return;
  const { currentTime, duration } = sound.audio, slider = $("place");
  slider.max = duration;
  slider.step = duration > 30 ? 1 : 0.1;
  slider.value = currentTime;
  $("time").textContent = `${clock(currentTime)} / ${clock(duration)}`;
  slider.setAttribute("aria-valuetext", `${clock(currentTime)} of ${clock(duration)}`);
}
// How far all are turned down; the audio thread has the last word.
function level(room) {
  const known = peaks.has(key());
  $("level").textContent = "The voices are equally loud either way: what you hear change is the bass and the treble. The ordinary boost gives 60 Hz and the very top as much as Contour does. "
    + (room < -0.04 ? `The song plays ${Math.abs(room).toFixed(1)} dB softer than in the file, whichever you hear, or its loudest places would be cut off.`
      : known ? "Nothing is turned down." : "");
}
function makeRoom() {
  const found = peaks.get(key());
  if (!sound || !found) return;
  const room = chart.room(found);
  sound.node.port.postMessage({ room });
  level(room);
}

// ---- the workers

function work(task, answer) {
  const worker = new Worker("contour/worker.js", { type: "module" });
  worker.onerror = () => broken("the worker did not start");
  worker.onmessage = ({ data }) => {
    if (data.refused) refuse(data.refused);
    else if (data.failed) broken(data.failed);
    else answer(data);
  };
  worker.postMessage({ file, ...turned(), ...task });
  return worker;
}
function refuse(words) {
  leave();
  $("refused").textContent = words;
  $("refused").hidden = false;
}
function broken(why) {
  console.error(why);
  refuse("Something went wrong that is not your file's fault. Load the page again.");
}
// For the highest samples, with the knobs as they are now.
function look() {
  const asked = key(), number = song;
  looking?.terminate();
  looking = work({ save: false }, (data) => {
    if (data.form && !form) known(data.form, number);
    if (data.peak === undefined) return;
    peaks.set(asked, { peak: data.peak, filePeak: data.filePeak });
    looking.terminate();
    looking = null;
    makeRoom();
  });
}
function known(found, number) {
  form = found;
  const channels = { 1: "mono", 2: "stereo" }[form.channels] ?? `${form.channels} channels, heard here as two`;
  $("form").textContent = `${clock(form.seconds)}, ${channels}, ${form.rate.toLocaleString("en")} Hz`;
  const most = Math.floor(form.mostTreble * 10) / 10; // it depends on the rate
  const asked = knobs.treble.value;
  if (Number(knobs.treble.max) !== most) knobs.treble.max = most;
  if (knobs.treble.value !== asked) turn(); // it went back to the end of the slider: so does the sound
  else label();
  $("save-it").hidden = false;
  begin(form.rate);
}
function save() {
  const begun = performance.now(), name = `${file.name.replace(/\.wave?$/i, "")}-contour.wav`;
  $("progress").value = 0;
  $("far").textContent = "";
  $("saved").textContent = "";
  $("working").hidden = false;
  $("save").hidden = true;
  $("stop").focus();
  saving = work({ save: true, peak: peaks.get(key())?.peak }, (data) => {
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
  if (moves) $("save").focus();
}
let result = null; // the address of the last one
function finish(made, name) {
  stop();
  if (result) URL.revokeObjectURL(result);
  result = URL.createObjectURL(made.result);
  const link = Object.assign(document.createElement("a"), { href: result, download: name, textContent: name });
  const [unit, one] = made.result.size < 1e6 ? ["KB", 1e3] : ["MB", 1e6];
  $("saved").replaceChildren("Saved as ", link, `, ${(made.result.size / one).toLocaleString("en", { maximumFractionDigits: 1 })} ${unit}, ${form.bits} bits. `
    + (made.turned < 0 ? `All of it is turned down by ${(-made.turned).toFixed(1)} dB, or the loudest places would be cut off.`
      : "Its loudest places fit as they are, so nothing was turned down."));
  link.click();
}

// ---- a file

function leave() {
  song += 1;
  clearTimeout(waiting);
  looking?.terminate();
  looking = null;
  stop();
  silence();
  file = form = null;
  peaks = new Map();
  for (const id of ["player", "silent", "save-it", "refused"]) $(id).hidden = true;
  $("saved").textContent = $("form").textContent = "";
}
function choose(chosen) {
  if (!chosen) return;
  leave();
  file = chosen;
  $("name").textContent = file.name;
  $("choose").textContent = "Choose another file";
  look();
}

// ---- what a person does

$("file").addEventListener("change", ({ target }) => {
  choose(target.files[0]);
  target.value = ""; // so that the same file can be chosen again
});
for (const knob of Object.values(knobs)) knob.addEventListener("input", turn);
$("knobs").addEventListener("submit", (event) => event.preventDefault());
$("knobs").addEventListener("reset", () => setTimeout(turn)); // after the browser has set them
$("play").addEventListener("click", async () => {
  if (!sound) return;
  const { audio, context } = sound;
  if (!audio.paused) return audio.pause();
  clearTimeout(rest);
  await context.resume();
  await audio.play().catch(() => {}); // it was paused again at once
});
for (const [one, other] of [["with", "plain"], ["plain", "with"]]) {
  $(one).addEventListener("change", () => {
    if ($(one).checked) $(other).checked = false;
    speak();
  });
}
$("turn").addEventListener("input", () => turnBass($("turn").value));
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
  label();
  Promise.all([Chart.load(), Travel.load(turnBass), Lift.load()]).then((made) => {
    [chart, travel, lift] = made;
    for (const id of ["tool", "travel", "lift-it"]) $(id).hidden = false;
    label();
    speak(); // a browser may keep the boxes as they were when the page is loaded again
  }, (error) => {
    console.error(error);
    $("none").hidden = false;
  });
} else $("none").hidden = false;
