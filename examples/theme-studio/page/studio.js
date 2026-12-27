// The page: it draws what the module says and passes on what a person does. No color of the theme
// is decided here, and none is held but as the text that the module gave, "#6d28d9" or
// "oklch(0.70165 0.22602 158.12)". What comes from the address goes to the module as it is, and
// what the module answers is put on the page as text.
import { Module } from "./module.js";
import { drawCharts, fitEvents, make, makePreviews } from "./preview.js";

const $ = (id) => document.getElementById(id);
const rows = (text) => text.split("\n").filter(Boolean).map((line) => line.split("\t"));
const within = (value) => Math.min(1, Math.max(0, value));
// Shows a color in the background of `at`, as this screen has it and through the eyes that the
// page is shown through. It keeps the true one, for when either changes.
const paint = (at, color) => {
  at.dataset.color = color;
  at.style.background = module.ask("shown", color);
};
const patch = (color) => {
  const out = make("i");
  if (color) paint(out, color);
  return out;
};
const formNames = ["light", "dark", "both"];
const gamutNames = ["sRGB", "P3"];
const usualHarmony = 2, ownHarmony = 4;
const harmonyWords = [
  "The neighbors on the color circle: calm.",
  "Three colors, evenly around the circle.",
  "The two beside the opposite: strong, but softer.",
  "Straight across the circle: the strongest pair.",
  "A second color of your own.",
  "Any color goes with gray. Here is a start.",
];
const grayWords = 5; // of these, the ones for a gray, which has no hue for a harmony to start from
// What is said in the field of a text that is no color, and of a field without a color.
const noColor = "Not a color yet: try #6d28d9 or sky blue.";
const noStrength = "At strength 0 all is gray. Raise it for colors.";
// While the strength moves, the field is drawn at a part of its size, a pixel for so many; and
// at a smaller one until the module has worked out all of it.
const coarse = 3, coarsest = 6;

let module, words, briefs, forms;
// What a person moves: the seed, the second color, or a role in form 0, 1 or 2 (both).
let target = { kind: "seed" };
let part = null;   // the part of a preview that was chosen, whose other roles are offered
const spot = { hue: 0, lightness: 0, strength: 1 }; // the knob; field.hpp says what a strength is
let shownColor = "";  // the color that the knob stands for
let fieldDrawn = "";    // the strength and the step that the field was drawn with
let moving = false;     // a slider is being dragged
let view = "form", output = "cpp", members = 5;
// Whose eyes the page is shown through, as look_through counts them: the one that was
// chosen, and the one that an open note is about, or 0.
let eyes = 0, lentEyes = 0;
// The same of the screens that the previews are as on, as show_as_on counts them: null when no
// note asks for others.
let asOn = 2, lentAsOn = null;
let groups = [];   // the notes, those that say one thing of one role in one form together
let frame = 0;     // the animation frame that will draw, or 0
const done = [], undone = []; // links: the designs up to this one, and those that were undone

const wantsDark = matchMedia("(prefers-color-scheme: dark)");
// As studio.css has them: in one column, or beside each other.
const oneColumn = matchMedia("(max-width: 1080px)");
// The light preview over the dark one, each as wide as the column (studio.css).
const stacked = matchMedia("(min-width: 1081px) and (max-width: 1639px)");
// Whether the screen says that it has Display P3, or Rec. 2020, and this browser can draw in it.
// A window moves between screens, so the answer changes.
const p3Screen = matchMedia("(color-gamut: p3)"), rec2020Screen = matchMedia("(color-gamut: rec2020)");
const drawsP3 = CSS.supports("color", "color(display-p3 0 1 0)") &&
  document.createElement("canvas").getContext("2d", { colorSpace: "display-p3" })
    .getContextAttributes?.().colorSpace === "display-p3";
// What is beyond P3 is drawn in P3's numbers below 0 and above 1, on a canvas of finer ones.
const finePixels = { colorSpace: "display-p3", pixelFormat: "rgba-float16" };
const drawsBeyondP3 = (() => {
  try {
    const pixels = new ImageData(new Float16Array(4), 1, 1, finePixels);
    return drawsP3 && pixels.data instanceof Float16Array;
  } catch {
    return false;
  }
})();
let screen = 0;       // 0 sRGB, 1 P3, 2 Rec. 2020
let chosenRange = -1; // the same of the colors to choose from, or -1: as the screen has them
// How far a color that was moved has gone since: the range does not shrink under a slider.
let reached = 0;
let range = 0;        // the one in use
const chosenIn = (id) => document.querySelector(`#${id} :checked`)?.value;
const choose = (id, value) => {
  for (const each of document.querySelectorAll(`#${id} input`)) each.checked = each.value === String(value);
};
const pageForm = () => {
  const chosen = $("page-look").value;
  return chosen === "auto" ? Number(wantsDark.matches) : Number(chosen);
};
const formOf = (who) => (who.form === 2 ? pageForm() : who.form);
const colorOf = (who) => who.kind === "seed" ? module.ask("seed")
  : who.kind === "second" ? module.ask("partner", "", ownHarmony)
  : who.kind === "third" ? module.ask("other_partner", "", ownHarmony)
  : module.ask("color_of", who.role, formOf(who));
const same = (a, b) => a.kind === b.kind && a.role === b.role && a.form === b.form;

// ---- changes

// Draws in the next frame, however many changes come before it.
function later() {
  frame ||= requestAnimationFrame(draw);
}
// Draws at once what waits for a frame.
function drawNow() {
  cancelAnimationFrame(frame);
  draw();
}

// Gives what the person moves the color that the module has in hand.
function put() {
  shownColor = module.ask("held");
  if (target.kind === "seed") module.call("set_seed");
  else if (target.kind === "second") module.call("set_second");
  else if (target.kind === "third") module.call("set_third");
  else if (!module.tell("give", target.role, target.form))
    notice("This theme has as many colors of its own as it can hold.");
  later();
}
const spotNow = () => [spot.hue, spot.lightness, spot.strength];
const putSpot = () => {
  module.call("pick", ...spotNow(), module.call("unrounded"));
  put();
};

// A change is complete: the address has it, and it can be undone.
function settle() {
  moving = false;
  drawNow();
  const link = module.ask("link");
  if (link === done.at(-1)) return;
  done.push(link);
  undone.length = 0;
  history.replaceState(null, "", "#" + link);
  drawUndo();
}
function change(what) {
  notice("");
  what();
  settle();
}
function go(from, to) {
  if (from === done ? done.length < 2 : undone.length === 0) return;
  to.push(from.pop());
  const link = done.at(-1);
  module.tell("read_link", link);
  history.replaceState(null, "", "#" + link);
  notice("");
  drawNow();
  drawUndo();
}
function drawUndo() {
  const was = document.activeElement;
  $("undo").disabled = done.length < 2;
  $("redo").disabled = undone.length === 0;
  // The keyboard does not stay on a button that has nothing more to do.
  if (was === $("undo") && was.disabled) $("redo").focus();
  if (was === $("redo") && was.disabled) $("undo").focus();
}

function notice(text) {
  $("notice-box").hidden = text === "";
  $("notice").textContent = text;
}

// Takes the design of the address. False when it has none that the module takes.
function readAddress() {
  const text = location.hash.slice(1);
  if (text === "") return false;
  let read = 0;
  try {
    read = module.tell("read_link", text);
  } catch (error) {
    if (!(error instanceof RangeError)) throw error; // longer than any link
  }
  if (read === 0) notice("The address is not a theme that this studio can read. It may have been cut off.");
  if (read === 2) notice("This link is from another version of the library: the same choices give somewhat other colors today.");
  return read !== 0;
}

// ---- the picker

// Takes the color that a person typed in hand: one that the module reads, a line of a style sheet
// with one, or what this browser knows as six digits, like rgb(109 40 217) or "sky blue". False
// when it is none.
const pen = document.createElement("canvas").getContext("2d");
function readTyped(typed) {
  const text = typed.replace(/\s+/g, " ").trim().replace(/^[\w-]+ ?:(?!:) ?/, "").replace(/ ?;$/, "");
  if (module.tell("read_color", text)) return true;
  pen.fillStyle = "transparent"; // stays when the browser does not know the text
  pen.fillStyle = /^[a-z ]+$/i.test(text) ? text.replaceAll(" ", "") : text;
  return /^#[0-9a-f]{6}$/.test(pen.fillStyle) && module.tell("read_color", pen.fillStyle) === 1;
}

function aim(who, at = null) {
  target = who;
  part = at;
  shownColor = "";
  reached = 0;
  later();
}

// The colors to choose from go as far as the person asked, or as the screen has them, and always
// as far as the color that they have.
function takeRange(color) {
  reached = Math.max(reached, module.tell("gamut_of", color));
  const wanted = Math.max(chosenRange < 0 ? screen : chosenRange, reached);
  $("range").value = wanted;
  if (wanted === range) return;
  range = wanted;
  module.call("range_over", range);
  shownColor = ""; // a strength is one of the range
}

function placeKnob() {
  const color = colorOf(target);
  takeRange(color);
  if (color !== shownColor) {
    shownColor = color;
    const strength = module.tell("spot_of", color, 2);
    if (strength > 0.01) spot.hue = module.tell("spot_of", color, 0); // a gray has no hue
    spot.lightness = module.tell("spot_of", color, 1);
    spot.strength = strength;
  }
  drawField();
  if (document.activeElement !== $("hex") || $("hex").getAttribute("aria-invalid") !== "true") {
    if (document.activeElement !== $("hex")) $("hex").value = color;
    $("hex").removeAttribute("aria-invalid");
  }
  const about = $("hex").hasAttribute("aria-invalid") ? noColor
    : spot.strength < 0.01 ? noStrength : module.ask("about_color", color);
  placeWords(about !== "");
  $("outside").classList.toggle("up", module.call("height_of", spot.lightness) > 0.6); // off the knob
  $("outside").hidden = about === "";
  if ($("outside").textContent !== about) $("outside").textContent = about;
  const shown = module.ask("shown", color);
  const knob = $("knob");
  // The hue slider is the field's width: both have a hue at the same share of it.
  const across = module.call("place_of", spot.hue) * 100;
  knob.style.left = across + "%";
  knob.style.top = module.call("height_of", spot.lightness) * 100 + "%";
  knob.style.background = shown;
  const hue = Math.round(spot.hue) % 360, lightness = Math.round(spot.lightness * 100);
  knob.setAttribute("aria-valuenow", hue);
  knob.setAttribute("aria-valuetext", `${color}, hue ${hue} degrees, lightness ${lightness} percent`);
  $("hex").classList.toggle("long", $("hex").value.length > 8);
  $("hue").setAttribute("aria-valuetext", `${hue} degrees`);
  $("lightness").setAttribute("aria-valuetext", `${lightness} percent`);
  const values = [across, spot.lightness * 100, module.call("along", spot.strength) * 100];
  ["hue", "lightness", "strength"].forEach((id, which) => {
    $(id).value = values[which];
    $(id).style.setProperty("--track", `linear-gradient(90deg, ${module.ask("track", "", which, ...spotNow())})`);
    $(id).style.setProperty("--at", shown);
  });
  $("ends").style.setProperty("--field", module.call("along", 1));
  let ends = "";
  for (const gamut of [0, 1]) {
    const end = module.call("gamut_end", gamut, spot.hue, spot.lightness), mark = $(`end-${gamut}`);
    mark.hidden = end >= 0.995;
    mark.style.setProperty("--at-end", end);
    if (!mark.hidden) ends += `, ${gamutNames[gamut]} ends at ${Math.round(end * 100)}`;
  }
  $("strength").setAttribute("aria-valuetext", `${Math.round(values[2])} percent${ends}`);
}

// The field depends on the strength, the range, the screen and the eyes alone. Until the module
// has worked all of it out, it has few pixels and no lines.
function drawField() {
  const whole = module.call("field_missing") === 0;
  const strength = Math.min(1, spot.strength), step = !whole ? coarsest : moving ? coarse : 1;
  const key = `${screen} ${range} ${strength} ${step} ${lentEyes || eyes}`;
  if (fieldDrawn === key) return;
  fieldDrawn = key;
  const [wide, high] = [module.call("field_width"), module.call("field_height")];
  const [width, height] = [wide / step, high / step], count = width * height * 4;
  if ($("canvas").width !== width || $("canvas").height !== height) {
    $("canvas").width = width;
    $("canvas").height = height;
  }
  const colorSpace = screen === 0 ? "srgb" : "display-p3";
  let image = null;
  if (module.call("field_is_wide")) {
    const pixels = module.bytes(module.call("draw_field_wide", strength, step), count * 4);
    image = new ImageData(new Float16Array(new Float32Array(pixels.buffer)), width, height, finePixels);
  } else {
    image = new ImageData(module.bytes(module.call("draw_field", strength, step), count), width, height, { colorSpace });
  }
  $("canvas").getContext("2d", { colorSpace, colorType: screen === 2 ? "float16" : "unorm8" }).putImageData(image, 0, 0);

  for (const gamut of [0, 1]) {
    const line = whole ? module.ask("gamut_line", "", gamut, strength) : "";
    $(`line-${gamut}`).setAttribute("viewBox", `0 0 ${wide} ${high}`);
    for (const path of $(`line-${gamut}`).children) path.setAttribute("d", line);
  }
}
// Works out the rest of the field between the frames, a few milliseconds at a time, and then the
// fields of the other ranges, so that the page waits for none of them.
function workAhead() {
  const waited = module.call("field_missing") !== 0, until = performance.now() + (moving ? 4 : 10);
  let left = 0;
  do left = module.call("field_ahead"); while (left !== 0 && performance.now() < until);
  if (waited && module.call("field_missing") === 0) later();
  if (left !== 0) setTimeout(workAhead);
}

// The person chose how far the colors go. One that goes farther comes with them.
function chooseRange(wanted) {
  const color = colorOf(target);
  chosenRange = wanted;
  reached = 0;
  if (module.tell("gamut_of", color) > wanted) {
    range = wanted;
    module.call("range_over", range);
    spot.strength = module.tell("spot_of", color, 2);
    putSpot();
  }
}

// The words for what is beyond those lines, away from the knob; not when a sentence says it.
function placeWords(said) {
  said ||= module.call("field_missing") !== 0;
  for (const gamut of [0, 1]) {
    const at = (axis) => module.call("beyond_at", gamut, axis, spot.strength, spot.hue, spot.lightness);
    const word = $(`word-${gamut}`), x = said ? -1 : at(0);
    word.hidden = x < 0;
    if (word.hidden) continue;
    word.textContent = gamut === screen ? "beyond this screen" : `beyond ${gamutNames[gamut]}`;
    word.style.left = `${x * 100}%`;
    word.style.top = `${at(1) * 100}%`;
  }
}

// Takes what the screen has that the window is on. A canvas keeps its first space, so each has
// its own.
function takeScreen() {
  screen = !p3Screen.matches || !drawsP3 ? 0 : rec2020Screen.matches && drawsBeyondP3 ? 2 : 1;
  module.call("show_on", screen);
  $("canvas").replaceWith($("canvas").cloneNode());
  fieldDrawn = "";
  shownColor = "";
  reached = 0;
  for (const each of document.querySelectorAll("[data-color]")) paint(each, each.dataset.color);
}

// Replaces the children of `place` when `key` changed, and keeps the keyboard where it was.
function rebuild(place, key, build, built = () => {}) {
  if (place.dataset.key === key) return;
  place.dataset.key = key;
  const focused = place.contains(document.activeElement) ? document.activeElement.dataset.at : null;
  place.replaceChildren(...build());
  built();
  if (focused === null) return;
  const again = [...place.querySelectorAll("[data-at]")];
  (again.find((each) => each.dataset.at === focused) ?? again[0] ?? place).focus();
}

function drawChips(given) {
  const own = module.call("harmony") === ownHarmony;
  const chips = [{ who: { kind: "seed" }, says: "Your color" },
    { who: { kind: "second" }, says: "Second color", small: own ? "" : "found for you", off: own && "second" }];
  const third = module.call("third");
  if (third) chips.push({ who: { kind: "third" }, says: "Third color", small: third === 1 ? "found for you" : "", off: "third" });
  else if (module.call("can_find_third")) chips.push({ who: { kind: "no third" }, says: "Add a third color" });
  for (const [form, role] of given)
    chips.push({ who: { kind: "role", role, form: Number(form) }, says: words.get(role),
      small: formNames[form], off: `${formNames[form]}.${role}` });
  if (target.kind === "role" && !chips.some((each) => same(each.who, target)))
    chips.push({ who: target, says: words.get(target.role), small: `${formNames[target.form]}, follows` });
  rebuild($("chips"), JSON.stringify([chips, target]), () => chips.map(({ who, says, small, off }) => {
    const button = make("button", { type: "button", "aria-pressed": same(who, target), "data-at": says + small },
      patch(), says, small ? make("small", {}, small) : "");
    button.onclick = () => aim(who);
    const chip = make("div", { class: "chip" }, button);
    if (who.kind === "no third") {
      chip.classList.add("offer");
      button.removeAttribute("aria-pressed");
      button.onclick = () => change(() => module.call("find_third"));
    }
    if (off) {
      // The third color goes; every other one goes back to what the theme finds, as "Reset color" does it.
      const [act, sign] = who.kind === "third" ? ["Remove", "\u00d7"] : ["Reset color", "\u21ba"];
      const remove = make("button", { type: "button", class: "off", "data-at": "off " + off,
        "aria-label": `${act}: ${says} ${small}`, title: act }, sign);
      remove.onclick = () => change(() => module.tell("undo_part", off));
      chip.append(remove);
    }
    return chip;
  }), () => {
    const chosen = $("chips").querySelector("[aria-pressed=true]").parentElement;
    $("chips").scrollLeft = chosen.offsetLeft - ($("chips").clientWidth - chosen.offsetWidth) / 2;
  });
  chips.forEach(({ who }, i) => {
    if (who.kind !== "no third") paint($("chips").children[i].querySelector("i"), colorOf(who));
  });
}

// Beside the previews the field gets all the height that the window has, with the verdict under it
// still in sight. The box of the snippet, under the previews, goes to the end of the window, and
// has a usual snippet's height where that is less. What stands around them is as high as the
// letters of this system make it, so it is measured.
function fit() {
  if (oneColumn.matches) return $("studio").removeAttribute("style");
  const box = (at) => at.getBoundingClientRect();
  const between = (least, value, most) => Math.min(most, Math.max(least, value));
  const [picker, code, output] = [".picker", ".code", ".output"].map((each) => document.querySelector(each));
  const field = $("canvas").offsetHeight, wide = $("canvas").offsetWidth;
  const line = parseFloat(getComputedStyle(output).lineHeight);
  const under = $("notes-title").offsetHeight + 24;
  const canvas = between(160, innerHeight - under - (box(picker).bottom + scrollY - field), wide * 0.7);
  const least = code.offsetHeight - output.offsetHeight + 6 * line + 2;
  const high = between(least, innerHeight - 10 - (box(code).top + scrollY), least + 6 * line);
  $("studio").style.setProperty("--canvas-high", `${Math.round(canvas)}px`);
  $("studio").style.setProperty("--code-high", `${high}px`);
}

// In one column the row of a part goes with the field, which stays in sight while the part is
// changed, and the remarks come last: above the previews they would move them.
function placeRow() {
  if (oneColumn.matches) {
    $("mover").append($("role-row"));
    $("shown").before($("hint"));
    $("shown").after($("series"));
  } else {
    $("shown").before($("role-row"));
    $("role-row").prepend($("hint"));
    $("role-row").append($("series"));
  }
  $(oneColumn.matches ? "use-side" : "color-side").append($("verdict"));
}
// Does what changes the height of the page above `at`, and leaves `at` where the eye had it, but
// below the field that stays.
function keepInSight(at, what) {
  const before = at.getBoundingClientRect().top;
  what();
  drawNow();
  if (!oneColumn.matches) return;
  const stays = $("mover").classList.contains("stays") ? $("mover").offsetHeight : 0;
  document.documentElement.style.scrollPaddingTop = `${stays + 12}px`;
  scrollBy(0, at.getBoundingClientRect().top - Math.max(before, stays + 28));
}

function drawRole() {
  const isRole = target.kind === "role";
  $("mover").classList.toggle("stays", isRole);
  $("hint").hidden = isRole;
  document.querySelectorAll(".of-role").forEach((each) => (each.hidden = !isRole));
  if (!isRole) return;
  choose("where", target.form);
  const roles = (part?.dataset.roles ?? target.role).split(" ");
  rebuild($("shades"), JSON.stringify([roles, target]), () => roles.map((role) => {
    const button = make("button", { type: "button", "aria-pressed": role === target.role, "data-at": role },
      patch(), role === roles[0] ? words.get(role) : briefs.get(role));
    button.onclick = () => aim({ ...target, role }, part);
    return button;
  }));
  roles.forEach((role, i) => {
    paint($("shades").children[i].querySelector("i"), module.ask("color_of", role, formOf(target)));
  });
  const inForms = target.form === 2 ? [0, 1] : [target.form];
  const nothing = !inForms.some((form) => module.tell("is_given", target.role, form));
  if (nothing && document.activeElement === $("take-back")) $("shades").querySelector("[aria-pressed=true]").focus();
  $("take-back").disabled = nothing;
}

function drawRecipe() {
  const which = module.call("harmony");
  choose("harmony", which);
  // Each choice shows all the partners that it finds.
  document.querySelectorAll("#harmony .partners").forEach((partners, i) => {
    const none = i === ownHarmony && which !== ownHarmony;
    const [first, other] = partners.children;
    const others = none ? "" : module.ask("other_partner", "", i);
    first.classList.toggle("none", none);
    other.hidden = !others;
    if (none) {
      first.style.background = "";
      delete first.dataset.color;
    } else {
      paint(first, module.ask("partner", "", i));
    }
    if (others) paint(other, others);
  });
  // The neighbor and the opposite of a gray are one color, which the library lends it.
  const isGray = module.ask("partner", "", 0) === module.ask("partner", "", 3);
  const words = isGray && which !== ownHarmony ? grayWords : which;
  [...$("about-harmony").children].forEach((each, i) => each.classList.toggle("now", i === words));
  choose("contrast", module.call("high_contrast"));
}

// ---- the previews

const inChartColors = () => view === "chart" || view === "dashboard";
// What is seen of a form's or a view's parts: some have only their room there, or not even that.
const seenParts = (within) => [...within.querySelectorAll(".part:not(.away, [hidden], [hidden] > *)")];
function partsOf(form) {
  return [...seenParts(forms[form].querySelector(".view:not([hidden])")), ...forms[form].querySelectorAll(".level")];
}
// The part that shows a role: one that is about it first.
const partFor = (form, role) => partsOf(form).find((each) => each.dataset.roles.split(" ")[0] === role)
  ?? partsOf(form).find((each) => each.dataset.roles.split(" ").includes(role));

// The screens that the previews are as on: others than this one when it shows a difference.
const isWide = () => screen > 0 && module.call("widest") > 0;
const shownAsOn = () => (isWide() ? lentAsOn ?? asOn : 2);
function takeScreens() {
  module.call("show_as_on", shownAsOn());
  $("as-on-row").hidden = !isWide();
  $("as-on").options[1].hidden = Math.min(screen, module.call("widest")) < 2;
  $("as-on").value = shownAsOn();
  $("as-on-row").classList.toggle("other", shownAsOn() !== 2);
}

// From here on every color of the page is as those people see it, and the page says so where a
// person is, with the way back. What was painted before is painted again.
function takeEyes() {
  const through = lentEyes || eyes;
  if ($("eyes-on").dataset.through === String(through)) return;
  $("eyes-on").dataset.through = through;
  module.call("look_through", through);
  $("eyes").value = through;
  $("eyes-row").classList.toggle("other", through !== 0);
  $("eyes-on").hidden = through === 0;
  $("eyes-words").textContent = through ? `This page as ${$("eyes").selectedOptions[0].text} see it` : "";
  for (const each of document.querySelectorAll("[data-color]")) paint(each, each.dataset.color);
}

// ", green-blind" after the name of a picture that is not what most people see, and ", on sRGB
// screens" when it is not what this one shows.
const seenBy = () => (lentEyes || eyes ? `, ${$("eyes").selectedOptions[0].text.split(" ")[0]}` : "") +
  (shownAsOn() === 2 ? "" : `, on ${$("as-on").selectedOptions[0].text}`);

function drawPreviews() {
  forms.forEach((form, i) => {
    form.style.cssText = $("glance").children[i].style.cssText = module.ask("style", "", i);
    form.querySelector(".head small").textContent = seenBy();
    for (const each of form.querySelectorAll(".view")) each.hidden = each.dataset.view !== view;
  });
  document.querySelectorAll(".chosen").forEach((each) => {
    each.classList.remove("chosen");
    each.setAttribute("aria-pressed", false);
  });
  if (target.kind === "role") {
    for (const form of target.form === 2 ? [0, 1] : [target.form]) {
      const at = part?.closest("[data-form]") === forms[form] ? part : partFor(form, target.role);
      at?.classList.add("chosen");
      at?.setAttribute("aria-pressed", true);
    }
  }
  const charted = module.call("charted");
  const lines = charted || members, wide = stacked.matches ? 560 : 400;
  if ($("shown").dataset.lines !== `${lines} ${wide}`) {
    $("shown").dataset.lines = `${lines} ${wide}`;
    drawCharts($("shown"), lines, wide);
    fitEvents($("shown"));
  }
  $("members").value = lines;
  $("chart-in").textContent = charted ? "Take them out of the theme" : "Add them to the theme";
  $("series").classList.toggle("away", !inChartColors() || (!oneColumn.matches && target.kind === "role"));
  for (const each of $("views").children) select(each, each.dataset.view === view);
}
function select(tab, selected) {
  tab.setAttribute("aria-selected", selected);
  tab.tabIndex = selected ? 0 : -1;
  if (selected) $(tab.getAttribute("aria-controls")).setAttribute("aria-labelledby", tab.id);
}

// ---- the notes

function markOf(group) {
  return make("button", { type: "button", class: `mark w${group.weight}`, "aria-label": group.says, "aria-haspopup": "dialog" },
    group.weight === 0 ? "i" : "!");
}
function drawNotes() {
  const found = rows(module.ask("note_list")).map(([form, weight, first, second, says, numbers, who, on], index) =>
    ({ index, form: Number(form), weight: Number(weight), first, second, says, numbers, who: Number(who), on: Number(on), more: 0 }));
  groups = [];
  for (const note of found) {
    const twin = groups.find((each) => each.form === note.form && each.first === note.first && each.weight === note.weight);
    if (twin) twin.more += 1;
    else groups.push(note);
  }
  const faults = groups.filter((each) => each.weight === 2).length;
  const remarks = groups.filter((each) => each.weight === 1).length;
  $("not-yet").hidden = faults === 0 || output !== "cpp";
  const things = (count) => (count === 1 ? "One thing" : `${count} things`);
  $("notes-title").textContent = faults ? `${things(faults)} to mend before this compiles`
    : remarks ? `${remarks === 1 ? "One remark" : `${remarks} remarks`} on this theme`
    : groups.length ? `Nothing to mend, and ${things(groups.length).toLowerCase()} to know`
    : "Everything here can be read and told apart";
  $("verdict").dataset.weight = faults ? 2 : remarks ? 1 : 0;
  rebuild($("notes"), JSON.stringify([groups]), () => groups.map((group, i) => {
    const more = group.more ? ` And ${group.more} more like it.` : "";
    const mark = make("span", { class: `mark w${group.weight}`, "aria-hidden": "true" }, group.weight === 0 ? "i" : "!");
    const button = make("button", { type: "button", "data-at": i, "aria-haspopup": "dialog" }, mark,
      make("span", {}, group.says, make("small", {}, `In the ${formNames[group.form]} form. ${group.numbers}${more}`)));
    button.onclick = () => openNote(group, button);
    return make("li", {}, button);
  }));
  placeMarks();
}
// The marks stand at their parts. Their places change with the view and the page's width, not
// with a color.
function placeMarks(anew = false) {
  if (anew) fitEvents($("shown"));
  const key = JSON.stringify([view, $("shown").dataset.lines, groups.map(({ form, first, second, weight, says }) => [form, first, second, weight, says])]);
  if (!anew && $("shown").dataset.marks === key) return;
  $("shown").dataset.marks = key;
  $("shown").querySelectorAll(".mark").forEach((each) => each.remove());
  const taken = new Set();
  for (const group of groups) {
    const at = partFor(group.form, group.first) ?? partFor(group.form, group.second);
    if (!at || taken.has(at)) continue; // the list below has every note
    taken.add(at);
    const mark = markOf(group);
    const [box, around] = [at.getBoundingClientRect(), forms[group.form].getBoundingClientRect()];
    mark.style.left = `${box.right - around.left}px`;
    mark.style.top = `${box.top - around.top}px`;
    mark.onclick = () => openNote(group, mark);
    forms[group.form].append(mark);
  }
}

// The two colors of a note as they lie together: a preview does not show every pair.
function sample(drawn, [front, behind, onFront]) {
  const out = make("div", { class: `sample ${drawn}` });
  out.style.background = behind;
  if (drawn === "pair") {
    out.append(make("i"), make("i"));
    out.children[0].style.background = front;
  } else if (drawn === "text") {
    out.append("Can you read it?");
    out.style.color = front;
  } else {
    const button = make("b", {}, "Button");
    button.style.background = front;
    button.style.color = onFront;
    out.append(button);
  }
  return out;
}

function openNote(group, from) {
  const say = $("say");
  // What the note warns of is to be seen, until it closes: through those eyes, on those screens.
  lentEyes = group.who;
  lentAsOn = group.on;
  drawNow(); // the ways are those of the design as it is
  const [[drawn, ...pair], ...ways] = rows(module.ask("way_list", "", group.index));
  const after = make("figure", { "aria-live": "off" });
  const preview = (colors) => after.replaceChildren(make("figcaption", {}, "After" + seenBy()), sample(drawn, colors));
  preview(ways[0].slice(2));
  const buttons = ways.map(([text, color, ...colors], i) => {
    const button = make("button", { type: "button", class: i === 0 ? "go" : "quiet" }, text);
    button.onpointerenter = button.onfocus = () => preview(colors);
    if (color) button.append(make("span", { class: "to" }, color)), button.prepend(patch(color));
    button.onclick = () => {
      say.hidePopover();
      change(() => module.call("take_way", i));
      $("told").textContent = `Done: ${text}. ${$("notes-title").textContent}.`;
      $("notes-title").focus();
    };
    return button;
  });
  say.replaceChildren(make("h2", { id: "say-words" }, group.says),
    make("p", {}, `${group.numbers}${group.more ? ` And ${group.more} more like it.` : ""}`),
    make("div", { class: "samples", "aria-hidden": "true" },
      make("figure", {}, make("figcaption", {}, "Now" + seenBy()), sample(drawn, pair)), after),
    make("div", { class: "ways" }, ...buttons));
  openAt(say, from);
  buttons[0]?.focus();
}
// Opens a box below what was pressed, or above it, inside the window.
function openAt(over, from) {
  const box = from.getBoundingClientRect();
  over.showPopover({ source: from }); // the Tab key then goes on from there
  const room = document.documentElement.clientWidth - over.offsetWidth - 12;
  const below = box.bottom + 8 + over.offsetHeight < innerHeight;
  over.style.left = `${Math.max(12, Math.min(room, box.left - 20))}px`;
  over.style.top = `${below ? box.bottom + 8 : Math.max(12, box.top - over.offsetHeight - 8)}px`;
}

// ---- the snippet

// The sheet, which the library writes without a space, a declaration on each line.
function sheet() {
  let deep = 0;
  return module.ask("sheet").split(/(?<=[{}]|;(?!base64))/).map((piece) => {
    if (piece.endsWith("}")) deep -= 1;
    const line = "  ".repeat(Math.max(0, deep)) + piece.replace(/:(?=#|oklch|light)/, ": ").replace(/\{$/, " {");
    if (piece.endsWith("{")) deep += 1;
    return line;
  }).join("\n") + "\n";
}

function drawOutput() {
  for (const each of $("outputs").children) select(each, each.dataset.output === output);
  document.querySelectorAll(".pins > div").forEach((each, i) => each.classList.toggle("away", (output === "css") !== (i === 1)));
  $("pin").checked = module.call("pinned") === 1;
  $("oklch").checked = module.call("unrounded") === 1;
  $("pixel-row").hidden = module.call("widest") < 1;
  $("pixel").checked = module.call("pixel") === 1;
  $("hdr-row").hidden = module.call("widest") < 2;
  $("hdr").checked = module.call("on_hdr") === 1;
  const place = $("output");
  const text = output === "cpp" ? module.ask("snippet", "", 1) : sheet();
  const key = output + text;
  if (place.dataset.key === key) return;
  const bare = (line) => line.replace(/;$/, ""); // the last call of a recipe has the ';'
  const before = place.dataset.key?.startsWith("cpp") ? new Set(place.dataset.key.slice(3).split("\n").map(bare)) : null;
  const seen = new Set();
  rebuild(place, key, () => text.trimEnd().split("\n").map((line) => {
    const [part, code] = output === "cpp" ? line.split("\t") : ["", line];
    const words = make("span");
    // A small patch before each color; the pieces between are text. A condition has none. The
    // numbers of theme::oklch() have commas between them, those of a sheet's have not.
    for (const piece of code.split(/((?:0x|#)[0-9a-f]{6}\b|(?<!^ *@.*)(?:theme::)?oklch\([^)]*\))/)) {
      if (/^(0x|#)[0-9a-f]{6}$/.test(piece)) words.append(patch("#" + piece.slice(-6)));
      if (/^(theme::)?oklch\(/.test(piece)) words.append(patch(piece.replace("theme::", "").replaceAll(",", "")));
      words.append(piece);
    }
    const out = make("div", { class: "line" }, words);
    if (part && part !== "seed" && !seen.has(part)) {
      seen.add(part);
      const remove = make("button", { type: "button", "aria-label": `Remove: ${code.trim()}`, title: "Remove this line", "data-at": part }, "\u00d7");
      remove.onclick = () => change(() => module.tell("undo_part", part));
      out.append(remove);
    }
    if (before && output === "cpp" && !before.has(bare(line))) out.classList.add("fresh");
    return out;
  }), () => {
    // What was just made is in sight: the box scrolls to it, and the page stays.
    const fresh = [...place.querySelectorAll(".fresh")].at(-1);
    if (!fresh) return;
    const [box, line] = [place.getBoundingClientRect(), fresh.getBoundingClientRect()];
    // The box itself can go on below the window.
    const bottom = Math.min(box.bottom, innerHeight - 8);
    if (line.bottom > bottom) place.scrollTop += line.bottom - bottom;
    else if (line.top < box.top) place.scrollTop -= box.top - line.top;
  });
}

async function copy() {
  drawNow();
  const text = output === "cpp" ? module.ask("snippet", "", 0) : sheet();
  let copied = true;
  try {
    await navigator.clipboard.writeText(text);
  } catch { // a page that did not come over https has no clipboard
    const area = make("textarea", { class: "unseen" });
    area.value = text;
    document.body.append(area);
    area.select();
    copied = document.execCommand("copy");
    area.remove();
    $("copy").focus();
  }
  $("copy").textContent = copied ? "Copied" : "Failed"; // no word wider than "Copied" (studio.css)
  $("told").textContent = copied ? "Copied" : "Not copied. Select the text to copy it.";
  if (!copied) notice("Your browser did not let the page copy. Select the text to copy it.");
  setTimeout(() => ($("copy").textContent = "Copy"), 1500);
}

// Takes the theme of the pasted snippet, or says at which line it is none, and why.
function takePaste() {
  const box = $("pasted");
  let read = 0, why = "This is longer than any snippet.", line = 0;
  try {
    read = module.tell("read_snippet", box.value);
    line = module.call("paste_line");
    if (read === 0) why = `Line ${line}: ${module.ask("paste_reason")}`;
  } catch (error) {
    if (!(error instanceof RangeError)) throw error;
  }
  $("paste-why").hidden = read !== 0;
  $("paste-why").textContent = read === 0 ? why : "";
  box.setAttribute("aria-invalid", read === 0);
  if (read === 0) {
    box.focus();
    if (line === 0) return;
    const before = box.value.split("\n").slice(0, line - 1).join("\n").length + (line > 1);
    const end = box.value.indexOf("\n", before);
    box.setSelectionRange(before, end < 0 ? box.value.length : end);
    box.scrollTop = Math.max(0, line - 3) * 20; // a line is 20px high (studio.css)
    return;
  }
  $("paste-box").hidePopover();
  box.value = "";
  aim({ kind: "seed" });
  change(() => {});
  if (read === 2) notice("This snippet is from another version of the library: the same choices give somewhat other colors today.");
  $("told").textContent = `The theme of the snippet is here. ${$("notes-title").textContent}.`;
  $("paste").focus();
}

// ---- drawing

function draw() {
  frame = 0;
  module.call("refresh", inChartColors() ? members : 0);
  if (target.kind === "third" && !module.call("third")) aim({ kind: "seed" });
  document.querySelectorAll("[data-roles*=third]").forEach((each) => each.classList.toggle("away", !module.call("third")));
  takeScreens();
  takeEyes();
  const dark = pageForm();
  document.documentElement.style.cssText =
    `${module.ask("style", "", 2 + dark)};color-scheme:${formNames[dark]}`;
  placeKnob();
  drawChips(rows(module.ask("given_list")));
  drawRole();
  drawRecipe();
  drawPreviews();
  drawOutput();
  drawNotes();
}

// ---- what a person does

// Tabs: the arrow keys go through them, as the pattern for tabs has it.
function tabs(id, chosen) {
  const list = $(id);
  list.onclick = (event) => event.target.closest("[role=tab]") && chosen(event.target.closest("[role=tab]"));
  list.onkeydown = (event) => {
    const step = { ArrowLeft: -1, ArrowRight: 1 }[event.key];
    if (!step) return;
    event.preventDefault();
    const all = [...list.children];
    const next = all[(all.indexOf(document.activeElement) + step + all.length) % all.length];
    chosen(next);
    next.focus();
  };
}

function choosePart(at, form) {
  const roles = at.dataset.roles?.split(" ") ?? [at.dataset.surface];
  keepInSight(at, () => aim({ kind: "role", role: roles[0], form }, at.dataset.roles ? at : null));
  $("told").textContent = `${words.get(roles[0])}, ${formNames[form]}: the color field and the sliders change it now.`;
}

function listen() {
  const field = $("field"), knob = $("knob");
  const drag = (event) => {
    const box = field.getBoundingClientRect();
    spot.hue = module.call("hue_at", within((event.clientX - box.left) / box.width));
    spot.lightness = module.call("lightness_at", within((event.clientY - box.top) / box.height));
    spot.strength = Math.min(1, spot.strength); // the field shows no more
    putSpot();
  };
  field.onpointerdown = (event) => {
    if (event.button !== 0) return;
    event.preventDefault();
    knob.focus({ focusVisible: false });
    field.setPointerCapture(event.pointerId);
    field.onpointermove = drag;
    drag(event);
  };
  field.onpointerup = field.onpointercancel = () => {
    if (!field.onpointermove) return;
    field.onpointermove = null;
    settle();
  };
  knob.onkeydown = (event) => {
    const far = event.shiftKey ? 10 : 1;
    const step = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[event.key];
    if (!step) return;
    event.preventDefault();
    spot.hue = (spot.hue + step[0] * far + 360) % 360; // the hues are a circle
    spot.lightness = within(spot.lightness - step[1] * far / 100);
    putSpot();
  };
  knob.onkeyup = (event) => event.key.startsWith("Arrow") && settle();

  // `moved` takes the slider's value; `stepped`, by how many degrees or percent a key moves it.
  const slider = (id, moved, stepped) => {
    $(id).oninput = (event) => {
      moving = true;
      moved(Number(event.target.value));
      putSpot();
    };
    $(id).onchange = settle;
    // A key goes a whole degree or percent, or with Shift a tenth, which is fine enough for
    // every color.
    $(id).onkeydown = (event) => {
      const step = { ArrowLeft: -1, ArrowDown: -1, ArrowRight: 1, ArrowUp: 1 }[event.key];
      if (!step) return;
      event.preventDefault();
      stepped(step * (event.shiftKey ? 0.1 : 1));
      putSpot();
    };
    $(id).onkeyup = (event) => event.key.startsWith("Arrow") && settle();
  };
  const pullTo = (x) => (spot.strength = module.call("strength_at", within(x)));
  slider("hue", (value) => (spot.hue = module.call("hue_at", value / 100)),
    (by) => (spot.hue = Math.min(360, Math.max(0, spot.hue + by))));
  slider("lightness", (value) => (spot.lightness = value / 100),
    (by) => (spot.lightness = within(spot.lightness + by / 100)));
  slider("strength", (value) => pullTo(value / 100),
    (by) => pullTo(module.call("along", spot.strength) + by / 100));

  $("hex").oninput = () => {
    $("hex").classList.toggle("long", $("hex").value.length > 8);
    if (!readTyped($("hex").value)) {
      $("hex").setAttribute("aria-invalid", "true");
      return later();
    }
    $("hex").removeAttribute("aria-invalid");
    put();
    shownColor = "";
  };
  $("hex").onkeydown = (event) => {
    if (event.key !== "Enter") return;
    event.preventDefault();
    // What is no color stays to be mended, with the words for it.
    if (!$("hex").hasAttribute("aria-invalid")) $("hex").onchange();
  };
  $("hex").onchange = () => {
    if ($("hex").getAttribute("aria-invalid") === "true") $("hex").value = colorOf(target);
    $("hex").removeAttribute("aria-invalid");
    settle();
  };

  $("where").onchange = () => aim({ ...target, form: Number(chosenIn("where")) }, part);
  $("take-back").onclick = () => change(() => {
    module.tell("take_back", target.role, target.form);
    shownColor = "";
  });
  $("part-done").onclick = () => {
    const at = part ?? document.querySelector(".chosen") ?? $("shown");
    keepInSight(at, () => aim({ kind: "seed" }));
    at.focus({ preventScroll: true });
  };
  // It looks as if it could be pressed: that leads to the whole of what it shows.
  $("glance").onclick = () => $("views").scrollIntoView();
  oneColumn.addEventListener("change", placeRow);
  stacked.addEventListener("change", later);
  $("notice-close").onclick = () => {
    notice("");
    $("knob").focus({ preventScroll: true });
  };
  $("harmony").onchange = () => change(() => {
    const which = Number(chosenIn("harmony"));
    if (which !== ownHarmony) return module.call("set_harmony", which);
    module.call("keep_second");
    aim({ kind: "second" });
  });
  // A choice that finds two partners brings both. Pressed again after the third was taken away, it
  // brings it back; a choice that is already made sends no change.
  $("harmony").onclick = (event) => {
    const which = Number(event.target.value ?? NaN); // a press on the words comes as one on the input, too
    if (which === module.call("harmony") && module.call("can_find_third") && !module.call("third"))
      change(() => module.call("set_harmony", which));
  };
  $("contrast").onchange = () => change(() => module.call("set_contrast", Number(chosenIn("contrast"))));
  $("pin").onchange = () => change(() => module.call("set_pinned", Number($("pin").checked)));
  $("oklch").onchange = () => change(() => module.call("set_unrounded", Number($("oklch").checked)));
  $("pixel").onchange = () => change(() => module.call("set_pixel", Number($("pixel").checked)));
  $("hdr").onchange = () => change(() => module.call("set_on_hdr", Number($("hdr").checked)));
  $("range").onchange = () => change(() => chooseRange(Number($("range").value)));
  $("as-on").onchange = () => {
    asOn = Number($("as-on").value);
    drawNow();
  };

  tabs("views", (tab) => { view = tab.dataset.view; drawNow(); });
  tabs("outputs", (tab) => { output = tab.dataset.output; drawNow(); });
  $("members").onchange = () => change(() => {
    members = Number($("members").value);
    if (module.call("charted")) module.call("set_chart", members);
  });
  $("chart-in").onclick = () => change(() => module.call("set_chart", module.call("charted") ? 0 : members));

  forms.forEach((form, i) => {
    form.onclick = (event) => {
      if (event.target.closest(".mark, .chart, .lanes")) return;
      choosePart(event.target.closest("[data-roles]") ?? event.target.closest("[data-surface]"), i);
    };
    form.onkeydown = (event) => {
      const at = event.target.closest(".part");
      if (!at) return;
      if (event.key === "Enter" || event.key === " ") {
        event.preventDefault();
        return choosePart(at, i);
      }
      const step = { ArrowLeft: -1, ArrowUp: -1, ArrowRight: 1, ArrowDown: 1 }[event.key];
      if (!step) return;
      event.preventDefault();
      const all = seenParts(at.closest(".view"));
      const next = all[(all.indexOf(at) + step + all.length) % all.length];
      at.tabIndex = -1;
      next.tabIndex = 0;
      next.focus();
    };
  });

  $("eyes").onchange = () => {
    eyes = Number($("eyes").value);
    drawNow();
  };
  $("eyes-back").onclick = () => {
    eyes = lentEyes = 0;
    drawNow();
    $("eyes").focus({ preventScroll: true });
  };
  $("say").onbeforetoggle = (event) => {
    if (event.newState !== "closed" || lentAsOn === null) return;
    lentEyes = 0;
    lentAsOn = null;
    later();
  };

  // The button itself opens and closes the guide (index.html); it stands below that button.
  $("guide").onbeforetoggle = (event) => {
    if (event.newState !== "open") return;
    const box = $("how").getBoundingClientRect(), wide = document.documentElement.clientWidth;
    $("guide").style.left = `${Math.max(12, Math.min(box.left, wide - 12 - Math.min(440, wide - 24)))}px`;
    $("guide").style.top = `${box.bottom + 8}px`;
    $("guide").style.setProperty("--top", `${box.bottom + 8}px`);
  };
  $("copy").onclick = copy;
  $("paste").onclick = () => {
    $("paste-why").hidden = true;
    $("pasted").removeAttribute("aria-invalid");
    openAt($("paste-box"), $("paste"));
    $("pasted").focus();
  };
  // What is pasted is taken at once; what is typed waits for the button.
  $("pasted").oninput = (event) => event.inputType === "insertFromPaste" && takePaste();
  $("use-paste").onclick = takePaste;
  $("undo").onclick = () => go(done, undone);
  $("redo").onclick = () => go(undone, done);
  addEventListener("keydown", (event) => {
    if (!(event.ctrlKey || event.metaKey) || event.altKey || event.target.matches("input[type=text], textarea")) return;
    const key = event.key.toLowerCase();
    if (key !== "z" && key !== "y") return;
    event.preventDefault();
    if (key === "y" || event.shiftKey) go(undone, done);
    else go(done, undone);
  });
  $("page-look").onchange = later;
  $("not-yet").onclick = () => openNote(groups.find((each) => each.weight === 2), $("not-yet"));
  wantsDark.addEventListener("change", later);
  for (const each of [p3Screen, rec2020Screen]) each.addEventListener("change", () => {
    takeScreen();
    fit(); // a line more or less stands over the snippet (.proof)
    later();
  });
  addEventListener("resize", () => {
    fit();
    placeMarks(true);
  });
  addEventListener("hashchange", () => {
    notice("");
    if (readAddress()) settle();
  });
}

// Tells the module how this browser reads color(rec2020 ...), for a person who types one:
// browsers differ in the curve of its numbers.
function learnRec2020() {
  const pixel = document.createElement("canvas").getContext("2d");
  pixel.fillStyle = "color(rec2020 .5 .5 .5)";
  pixel.fillRect(0, 0, 1, 1);
  const [red] = pixel.getImageData(0, 0, 1, 1).data;
  if (red !== 0) module.call("learn_rec2020", red); // 0: it does not know such a color
}

function stop(error) {
  $("studio").hidden = true;
  $("stopped").hidden = false;
  $("stopped").textContent = `The studio stopped: ${error?.message ?? error}. Load the page again; the address has your theme.`;
}
addEventListener("error", (event) => stop(event.error ?? event.message));
addEventListener("unhandledrejection", (event) => stop(event.reason));

module = await Module.load("./theme_studio_module.wasm");
const roleNames = rows(module.ask("role_names"));
words = new Map(roleNames);
briefs = new Map(roleNames.map(([role, , brief]) => [role, brief]));
for (let count = 2; count <= 8; ++count) $("members").append(make("option", { value: count }, String(count)));
$("about-harmony").append(...harmonyWords.map((each) => make("span", {}, each)));
$("notes-title").tabIndex = -1;
forms = makePreviews($("shown"), words);
// With this rule Edge shows wide colors on this page (vtr/theme/css.hpp).
const widePixel = new CSSStyleSheet();
widePixel.replaceSync(module.ask("wide_pixel"));
document.adoptedStyleSheets = [widePixel];
learnRec2020();
takeScreen();
placeRow();
listen();
const linked = readAddress();
// The website has its own color here, so that the way to the studio changes none.
if (location.hash === "" && document.documentElement.dataset.first)
  module.tell("read_link", document.documentElement.dataset.first);
$("stopped").hidden = true;
$("studio").hidden = false;
draw();
fit();
placeMarks(true);
done.push(module.ask("link"));
if (linked) history.replaceState(null, "", "#" + done[0]);
drawUndo();
setTimeout(workAhead);
