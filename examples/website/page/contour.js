// The page of Contour. A worker (contour/worker.js) makes the result of the chosen file, and is
// ended and started again when a knob was turned. Two of the browser's own players have the
// original and the result, of which one is seen: so a change from one to the other goes on at the
// same place. Nothing is sent, and nothing is kept when the page is left.
const $ = (id) => document.getElementById(id);
const knobs = { strength: $("strength"), bass: $("bass"), treble: $("treble") };
const players = { before: $("before"), after: $("after") };
const LARGE = 256 << 20; // of such a file, no two results are kept at a time
const REST = 300; // milliseconds after the last turn of a knob

let file = null, form = null;
let worker = null, waiting = 0; // what makes the next result, and the timer before it
let loudness = {}; // before and after, in LUFS
let wish = 1; // how loud the person set the player

const listened = () => document.querySelector("[name=which]:checked").value;
const release = (player) => {
  if (player.src) URL.revokeObjectURL(player.src);
  player.removeAttribute("src");
  player.load();
};
const say = (words) => { $("said").textContent = words; };
const show = (what) => {
  for (const id of ["working", "stopped"]) $(id).hidden = id !== what;
};
const decibels = (value) => value.toFixed(1).replace("-", "\u2212");
const clock = (seconds) => {
  const whole = Math.round(seconds), rest = String(whole % 60).padStart(2, "0");
  return whole < 3600 ? `${Math.floor(whole / 60)}:${rest}`
    : `${Math.floor(whole / 3600)}:${String(Math.floor(whole / 60) % 60).padStart(2, "0")}:${rest}`;
};

function label() {
  const { strength, bass, treble } = knobs, high = Math.min(16, 0.4 * (form?.rate ?? 44100) / 1000);
  const says = {
    strength: `${Math.round(strength.value * 100)} %`,
    bass: `${bass.value > 0 ? "+" : ""}${decibels(Number(bass.value))} dB at 60 Hz`,
    treble: `+${decibels(Number(treble.value))} dB at ${Number(high.toFixed(1))} kHz`,
  };
  for (const [name, words] of Object.entries(says)) {
    $(`${name}-says`).textContent = words;
    knobs[name].setAttribute("aria-valuetext", words);
  }
}

// ---- the players

// How much each is turned down here, so that both are equally loud.
const share = (name) => {
  const louder = (loudness.after - loudness.before) * (name === "after" ? 1 : -1);
  return louder > 0 ? 10 ** (-louder / 20) : 1; // 1 for a loudness that is not there, too
};
function setVolume() {
  for (const [name, player] of Object.entries(players)) player.volume = wish * share(name);
}
for (const [name, player] of Object.entries(players)) {
  player.addEventListener("volumechange", () => {
    // By the person, if it is not what setVolume made.
    if (name === listened() && Math.abs(player.volume - wish * share(name)) > 0.001) {
      wish = Math.min(1, player.volume / share(name));
      setVolume();
    }
    for (const other of Object.values(players)) other.muted = player.muted;
  });
}
$("which").addEventListener("change", () => {
  const now = players[listened()], old = now === players.after ? players.before : players.after;
  const plays = !old.paused;
  old.pause();
  now.currentTime = old.currentTime;
  if (plays) now.play();
  old.hidden = true;
  now.hidden = false;
});
function hear(result) {
  const player = players.after, at = player.currentTime, plays = !player.paused;
  release(player);
  player.src = URL.createObjectURL(result);
  player.currentTime = at;
  if (plays) player.play();
  setVolume();
  const less = share("after") < 1 ? "after" : "before", by = -20 * Math.log10(share(less));
  $("loud").textContent = Number.isNaN(by) || !(by >= 0) || Number.isNaN(loudness.after)
    ? "This sound is too short or too quiet to measure how loud it is."
    : by < 0.05 ? "Both are equally loud."
      : player.volume === 1 && players.before.volume === 1
        ? "This browser does not let the page set the volume, and the louder one seems better: do not trust that."
        : `Both play equally loud here, since the louder one always seems better: ${less === "after" ? "the one with Contour" : "the original"} is turned down by ${by.toFixed(1)} dB. The file that you save is not.`;
}

// ---- the result

function stop() {
  clearTimeout(waiting);
  worker?.terminate();
  worker = null;
  $("save").removeAttribute("href");
}
function refuse(words) {
  stop();
  file = null;
  $("result").hidden = true;
  for (const player of Object.values(players)) release(player);
  $("refused").textContent = words;
  $("refused").hidden = false;
}
function make() {
  stop();
  if (file.size > LARGE) {
    $("ready").hidden = true;
    release(players.after);
  }
  const begun = performance.now();
  $("progress").value = 0;
  $("far").textContent = "";
  show("working");
  say("");
  worker = new Worker("contour/worker.js", { type: "module" });
  worker.onerror = () => broken("the worker did not start");
  worker.onmessage = ({ data }) => {
    if (data.refused) refuse(data.refused);
    else if (data.failed) broken(data.failed);
    else if (data.form) known(data.form);
    else if (data.result) finish(data);
    else {
      const left = (performance.now() - begun) / data.done * (1 - data.done) / 1000;
      $("progress").value = data.done;
      $("far").textContent = `${Math.floor(data.done * 100)} %${left > 10 ? `, about ${clock(left)} left` : ""}`;
    }
  };
  const [strength, bass, treble] = Object.values(knobs).map(({ value }) => Number(value));
  worker.postMessage({ file, strength, bass, treble });
}
function broken(why) {
  console.error(why);
  refuse("Something went wrong that is not your file's fault. Load the page again.");
}
function known(found) {
  form = found;
  const channels = { 1: "mono", 2: "stereo" }[form.channels] ?? `${form.channels} channels`;
  $("form").textContent = `${clock(form.seconds)}, ${channels}, ${form.rate.toLocaleString("en")} Hz`;
  const most = Math.floor(form.mostTreble * 10) / 10; // it depends on the rate
  const asked = knobs.treble.value;
  if (Number(knobs.treble.max) !== most) knobs.treble.max = most;
  label();
  if (knobs.treble.value !== asked) make(); // it went back to the end of the slider: so does the sound
}
function finish({ result, turned, before, after }) {
  worker.terminate();
  worker = null;
  show("ready");
  loudness = { before, after };
  hear(result);
  const save = $("save"), name = `${file.name.replace(/\.wave?$/i, "")}-contour.wav`;
  save.href = players.after.src;
  save.download = name;
  save.textContent = `Save ${name}`;
  const [unit, one] = result.size < 1e6 ? ["KB", 1e3] : ["MB", 1e6];
  $("level").textContent = `${(result.size / one).toLocaleString("en", { maximumFractionDigits: 1 })} ${unit}, ${form.bits} bits. ${turned < 0
    ? `All of it is turned down by ${(-turned).toFixed(1)} dB, or the loudest places would be cut off.`
    : "Its loudest places fit as they are, so nothing was turned down."}`;
  $("ready").hidden = false;
  say("The result is ready.");
}

function choose(chosen) {
  if (!chosen) return;
  stop();
  file = chosen;
  form = null;
  for (const player of Object.values(players)) release(player);
  players.before.src = URL.createObjectURL(file);
  $("refused").hidden = true;
  $("ready").hidden = true;
  $("result").hidden = false;
  $("name").textContent = file.name;
  $("form").textContent = "";
  $("choose").textContent = "Choose another file";
  make();
}
const later = () => {
  label();
  if (!file) return;
  stop();
  waiting = setTimeout(make, REST);
};

// ---- what a person does

$("file").addEventListener("change", ({ target }) => {
  choose(target.files[0]);
  target.value = ""; // so that the same file can be chosen again
});
for (const knob of Object.values(knobs)) {
  knob.addEventListener("input", label);
  knob.addEventListener("change", later);
}
$("knobs").addEventListener("submit", (event) => event.preventDefault());
$("knobs").addEventListener("reset", () => setTimeout(later)); // after the browser has set them
$("stop").addEventListener("click", () => {
  stop();
  show("stopped");
  $("again").focus();
});
$("again").addEventListener("click", make);
const holds = ({ dataTransfer }) => dataTransfer.types.includes("Files");
for (const [name, over] of [["dragenter", true], ["dragover", true], ["dragleave", false], ["drop", false]]) {
  addEventListener(name, (event) => {
    if (!holds(event)) return;
    event.preventDefault(); // or the browser would open the file
    $("drop").classList.toggle("over", over);
    if (name === "drop") choose(event.dataTransfer.files[0]);
  });
}

if (typeof WebAssembly === "object" && typeof Worker === "function") {
  $("tool").hidden = false;
  label();
} else $("none").hidden = false;
