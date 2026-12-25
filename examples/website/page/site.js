// The first page: a chosen line of the program shows where it is on the recorded screen, and the
// slider gives the page another theme, which vtr's own code works out (the studio's module).
// Without this script the page has the same words, in "What each option does".
const $ = (id) => document.getElementById(id);

// ---- the program and its screen

const screen = $("screen"), glass = $("glass"), dim = $("dim"), pause = $("pause");
const answer = $("answer"), underGlass = answer.nextElementSibling;
const still = "screen.png", moving = "screen.gif";
const oneColumn = matchMedia("(max-width: 62rem)"); // as site.css has it
let paused = matchMedia("(prefers-reduced-motion: reduce)").matches;
let chosen = null; // the button of the line that the screen shows

// A GIF cannot be stopped, so a stopped one is the picture of its last frame.
function showScreen() {
  const wanted = paused || chosen ? still : moving;
  screen.parentElement.querySelector("source")?.remove();
  if (screen.getAttribute("src") !== wanted) screen.src = wanted;
  pause.textContent = paused ? "Play" : "Pause";
  pause.hidden = Boolean(chosen);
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
  showScreen();
});
oneColumn.addEventListener("change", placeAnswer);
addEventListener("keydown", (event) => {
  if (event.key === "Escape" && chosen) choose(chosen);
});
showScreen();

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
