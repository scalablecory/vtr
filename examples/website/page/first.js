// The first page: a recorded boot, a slider that gives the page another theme, and Contour's curve
// under a knob. vtr's own code works out both, in the modules of the studio and of Contour.
// Without this script the page has its words and its links.
import { recording } from "./recording.js";

const $ = (id) => document.getElementById(id);

// Parts of hello-web's page that have been linked to as parts of this one.
const theirs = ["#program", "#routes-title", "#throws-title", "#sizes-title", "#whole", "#line-by-line"];
if (theirs.includes(location.hash)) location.replace(`hello-web.html${location.hash}`);

recording({ moving: "opening.gif" });

// What has a module of its own comes when it is near, not with the page.
function near(place, load, without) {
  new IntersectionObserver((seen, observer) => {
    if (!seen.some((each) => each.isIntersecting)) return;
    observer.disconnect();
    load().catch((error) => console.warn(without, error));
  }, { root: document, rootMargin: "200px" }).observe(place); // the margin holds in a frame too
}

// ---- the colors

const hue = $("hue"), seed = $("seed"), back = $("back"), studio = $("studio");
const first = seed.textContent, studioPage = studio.getAttribute("href");
const wantsDark = matchMedia("(prefers-color-scheme: dark)");
// The module, the lightness and strength that every hue is taken with, and where the slider
// starts. `changed`: the page wears another color than its own.
let module = null, lightness = 0, strength = 0, start = 0, changed = false, frame = 0;

function wear() {
  frame = 0;
  back.classList.toggle("away", !changed);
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

near($("color-title"), async () => {
  const { Module } = await import("./theme-studio/module.js");
  module = await Module.load("theme-studio/theme_studio_module.wasm");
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
}, "The colors stay as they are:");

// ---- Contour

near($("contour-title"), async () => (await import("./first_contour.js")).draw(), "No picture of Contour:");
