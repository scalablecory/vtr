// The first page: a chosen line of the program shows where it is on the recorded screen, and the
// slider gives the page another theme, which vtr's own code works out (the studio's module).
// Without this script the page has the same words, in "What each option does".
const $ = (id) => document.getElementById(id);

// ---- the program and its screen

const screen = $("screen"), glass = $("glass"), dim = $("dim"), pause = $("pause");
const answer = $("answer"), underGlass = answer.nextElementSibling;
const still = "screen.png", moving = "screen.gif";
const oneColumn = matchMedia("(max-width: 40rem), (max-width: 62rem) and (orientation: portrait)"); // as site.css has it
const calm = matchMedia("(prefers-reduced-motion: reduce)");
let paused = calm.matches;
let started = false; // the recording has come, and its last frame was seen for a while
let chosen = null; // the button of the line that the screen shows

// A GIF cannot be stopped, so a stopped one is the picture of its last frame. The page opens
// with that frame too, which is full of requests, and the recording goes on from it to its
// beginning, as it does each time round.
function showScreen() {
  const wanted = paused || chosen || !started ? still : moving;
  if (screen.getAttribute("src") !== wanted) screen.src = wanted;
  pause.textContent = paused ? "Play" : "Pause";
  pause.hidden = Boolean(chosen);
  $("speed").hidden = paused || Boolean(chosen);
}
function play() {
  started = true;
  showScreen();
}

// The words stand under the screen, or in one column under the line itself.
function placeAnswer() {
  if (chosen && oneColumn.matches) chosen.after(answer);
  else underGlass.before(answer);
}

function choose(line) {
  chosen?.setAttribute("aria-pressed", "false");
  chosen = line === chosen ? null : line;
  answer.replaceChildren();
  placeAnswer();
  glass.classList.toggle("asked", Boolean(chosen));
  if (chosen) {
    chosen.setAttribute("aria-pressed", "true");
    const words = $(`line-${chosen.dataset.line}`);
    answer.append(...[...words.childNodes].map((node) => node.cloneNode(true)));
    const { width, height } = dim.viewBox.baseVal;
    const places = chosen.dataset.places.split(";").filter(Boolean).map((place) => place.split(","));
    const holes = places.map(([x, y, w, h]) => `M${x} ${y}h${w}v${h}h-${w}z`).join("");
    dim.firstElementChild.setAttribute("d", places.length ? `M0 0H${width}V${height}H0z${holes}` : "");
  }
  showScreen();
  if (chosen && !oneColumn.matches) bringIntoView();
}

// Beside the last lines, or in a low window, the screen or the words under it can be cut: then
// the page moves by as much, and not so far that the chosen line goes.
function bringIntoView() {
  const above = glass.getBoundingClientRect().top - 8;
  const below = answer.getBoundingClientRect().bottom + 8 - innerHeight;
  const top = above < 0 ? above : Math.min(below, above, chosen.getBoundingClientRect().top - 8);
  if (above < 0 || top > 0) scrollBy({ top, behavior: calm.matches ? "auto" : "smooth" });
}

for (const text of document.querySelectorAll(".option")) {
  const button = document.createElement("button");
  button.type = "button";
  button.className = "option";
  button.append(...text.childNodes);
  Object.assign(button.dataset, text.dataset);
  button.setAttribute("aria-pressed", "false");
  button.addEventListener("click", () => choose(button));
  text.replaceWith(button);
}
$("hint").hidden = false;
pause.addEventListener("click", () => {
  paused = !paused;
  play();
});
oneColumn.addEventListener("change", placeAnswer);
addEventListener("keydown", (event) => {
  if (event.key === "Escape" && chosen) choose(chosen);
});
showScreen();
if (!paused) {
  const recording = new Image();
  recording.onload = () => setTimeout(play, 2500);
  recording.src = moving;
}

// ---- the routes

// A chosen route shows its way through the tree, where the tree stands beside the table.
const beside = matchMedia("(min-width: 62.01rem)"); // as site.css has it
let route = null;
function follow(next) {
  route?.setAttribute("aria-pressed", "false");
  for (const each of document.querySelectorAll(".trie .on")) each.classList.remove("on");
  route = next === route ? null : next;
  if (!route) return;
  route.setAttribute("aria-pressed", "true");
  for (const node of route.dataset.way.split(" "))
    document.querySelector(`.trie [data-node="${node}"]`).classList.add("on");
  document.querySelector(`.trie [data-route="${route.dataset.route}"]`).classList.add("on");
}
function offerRoutes() {
  if (route) follow(route);
  $("way-hint").hidden = !beside.matches;
  for (const each of document.querySelectorAll(".route")) {
    const other = document.createElement(beside.matches ? "button" : "span");
    other.className = "route";
    other.append(...each.childNodes);
    Object.assign(other.dataset, each.dataset);
    if (beside.matches) {
      other.type = "button";
      other.setAttribute("aria-pressed", "false");
      other.addEventListener("click", () => follow(other));
    }
    each.replaceWith(other);
  }
}
offerRoutes();
beside.addEventListener("change", offerRoutes);

// ---- the colors

const hue = $("hue"), seed = $("seed"), back = $("back"), studio = $("studio");
const first = seed.textContent, studioPage = studio.getAttribute("href");
const wantsDark = matchMedia("(prefers-color-scheme: dark)");
// The module, the lightness and strength that every hue is taken with, and where the slider
// starts. `changed`: the page wears another color than its own.
let module = null, lightness = 0, strength = 0, start = 0, changed = false, frame = 0;

function wear() {
  frame = 0;
  back.hidden = !changed;
  const degrees = module.call("hue_at", hue.value / 100);
  hue.setAttribute("aria-valuetext", `${Math.round(degrees)} degrees`);
  if (!changed) {
    document.documentElement.removeAttribute("style");
    seed.textContent = first;
    studio.href = studioPage;
    return;
  }
  module.call("pick", degrees, lightness, strength, 0);
  module.call("set_seed");
  module.call("refresh", 0);
  document.documentElement.style.cssText = module.ask("style", "", Number(wantsDark.matches));
  seed.textContent = module.ask("held").replace("#", "0x");
  studio.href = `${studioPage}#${module.ask("link")}`;
}
const later = () => { frame ||= requestAnimationFrame(wear); };

// The figure in the text: the slider's colors, and the same hues as HSL has them at full
// saturation, each with how light they are. vtr reads the lightness of both.
function compare() {
  const own = [], hsl = [], gray = [];
  $("own").style.background = hue.style.getPropertyValue("--track");
  const lightnessOf = (color) => `oklch(${module.tell("spot_of", color, 1)} 0 0)`;
  for (let i = 0; i <= 72; ++i) {
    module.call("pick", module.call("hue_at", i / 72), lightness, strength, 0);
    const color = module.ask("held");
    own.push(lightnessOf(color));
    const parts = [1, 3, 5].map((at) => parseInt(color.slice(at, at + 2), 16));
    const least = Math.min(...parts), most = Math.max(...parts);
    const pure = parts.map((part) => Math.round(255 * (part - least) / (most - least)));
    hsl.push("#" + pure.map((part) => part.toString(16).padStart(2, "0")).join(""));
    gray.push(lightnessOf(hsl.at(-1)));
  }
  for (const [id, colors] of [["own-light", own], ["hsl", hsl], ["hsl-light", gray]])
    $(id).style.background = `linear-gradient(90deg, ${colors})`;
}

async function load() {
  const { Module } = await import("./theme-studio/module.js");
  module = await Module.load("theme-studio/theme_studio.wasm");
  const color = first.replace("0x", "#");
  const spot = module.tell("spot_of", color, 0);
  lightness = module.tell("spot_of", color, 1);
  strength = module.tell("spot_of", color, 2);
  hue.value = start = module.call("place_of", spot) * 100;
  hue.style.setProperty("--track",
    `linear-gradient(90deg, ${module.ask("track", "", 0, spot, lightness, strength)})`);
  compare();
  for (const each of document.querySelectorAll(".live")) each.hidden = false;
  hue.addEventListener("input", () => { changed = true; later(); });
  back.addEventListener("click", () => {
    changed = false;
    hue.value = start;
    hue.focus();
    later();
  });
  wantsDark.addEventListener("change", later);
  later();
}

// The module comes when the slider is near, not with the page. Without it the page keeps its
// color, and the way to the studio is there.
new IntersectionObserver((seen, observer) => {
  if (!seen.some((each) => each.isIntersecting)) return;
  observer.disconnect();
  load().catch((error) => console.warn("The colors stay as they are:", error));
}, { rootMargin: "400px" }).observe($("color-title"));
