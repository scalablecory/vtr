// The page: it draws what the module says and passes on what a person does. No color is decided
// here. What comes from the address goes to the module as it is, and what the module answers is
// put on the page as text.
import { Module } from "./module.js";
import { drawCharts, make, makePreviews } from "./preview.js";

const $ = (id) => document.getElementById(id);
const css = (code) => "#" + code.toString(16).padStart(6, "0");
const rows = (text) => text.split("\n").filter(Boolean).map((line) => line.split("\t"));
const within = (value) => Math.min(1, Math.max(0, value));
// Shows a color in the background of `at`, through the eyes that the page is shown through. It
// keeps the true one, for when they change.
const paint = (at, code) => {
  at.dataset.color = code;
  at.style.background = css(module.call("shown", code));
};
const patch = (code) => {
  const out = make("i");
  paint(out, code);
  return out;
};
const codeOf = (text) => parseInt(text.slice(-6), 16);
const formNames = ["light", "dark", "both"];
const usualHarmony = 2, ownHarmony = 4;
const harmonyWords = [
  "A close neighbor on the color circle: calm.",
  "A third of the circle away: one of a triad\u2019s two partners.",
  "Next to the opposite: strong, and does not fight.",
  "Straight across the circle: the strongest pair.",
  "A second color of your own.",
];
// While the strength moves, the field is drawn at a part of its size: a pixel for so many.
const coarse = 3;

let module, words, briefs, forms;
// What a person moves: the seed, the second color, or a role in form 0, 1 or 2 (both).
let target = { kind: "seed" };
let part = null;   // the part of a preview that was chosen, whose other roles are offered
const spot = { hue: 0, lightness: 0, strength: 1 }; // the knob; field.hpp says what a strength is
let shownColor = -1;  // the color that the knob stands for
let fieldDrawn = "";    // the strength and the step that the field was drawn with
let moving = false;     // a slider is being dragged
let view = "form", output = "cpp", members = 5;
// Whose eyes the page is shown through, as look_through counts them: the one that was
// chosen, and the one that an open note is about, or 0.
let eyes = 0, lentEyes = 0;
let groups = [];   // the notes, those that say one thing of one role in one form together
let frame = 0;     // the animation frame that will draw, or 0
const done = [], undone = []; // links: the designs up to this one, and those that were undone

const wantsDark = matchMedia("(prefers-color-scheme: dark)");
const oneColumn = matchMedia("(max-width: 1080px)"); // as studio.css has it
// Whether the screen shows Display P3, and this browser can draw in it. A window moves between
// screens, so the answer changes.
const p3Screen = matchMedia("(color-gamut: p3)");
const drawsP3 = CSS.supports("color", "color(display-p3 0 1 0)") &&
  document.createElement("canvas").getContext("2d", { colorSpace: "display-p3" })
    .getContextAttributes?.().colorSpace === "display-p3";
let space = "srgb"; // of the field
const chosenIn = (id) => document.querySelector(`#${id} :checked`)?.value;
const choose = (id, value) => {
  for (const each of document.querySelectorAll(`#${id} input`)) each.checked = each.value === String(value);
};
const pageForm = () => {
  const chosen = $("page-look").value;
  return chosen === "auto" ? Number(wantsDark.matches) : Number(chosen);
};
const formOf = (who) => (who.form === 2 ? pageForm() : who.form);
const colorOf = (who) => who.kind === "seed" ? module.call("seed")
  : who.kind === "second" ? module.call("partner", ownHarmony)
  : module.tell("color_of", who.role, formOf(who));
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

// Gives what the person moves a color.
function put(code) {
  shownColor = code;
  if (target.kind === "seed") module.call("set_seed", code);
  else if (target.kind === "second") module.call("set_second", code);
  else if (!module.tell("give", target.role, target.form, code))
    notice("This theme has as many colors of its own as it can hold.");
  later();
}
const spotNow = () => [spot.hue, spot.lightness, spot.strength];
const putSpot = () => put(module.call("pick", ...spotNow()));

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
  $("undo").disabled = done.length < 2;
  $("redo").disabled = undone.length === 0;
}

function notice(text) {
  $("notice").textContent = text;
  $("notice").hidden = text === "";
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

function aim(who, at = null) {
  target = who;
  part = at;
  shownColor = -1;
  later();
}

function placeKnob() {
  const code = colorOf(target);
  if (code !== shownColor) {
    shownColor = code;
    const strength = module.call("spot_of", code, 2);
    if (strength > 0.01) spot.hue = module.call("spot_of", code, 0); // a gray has no hue
    spot.lightness = module.call("spot_of", code, 1);
    spot.strength = strength;
  }
  drawField();
  const outside = module.call("is_outside", ...spotNow()) === 1;
  placeWord(outside);
  $("outside").hidden = !outside;
  if (outside) $("outside").textContent = `Beyond sRGB: the theme holds ${css(code)}, the nearest`;
  const shown = outside ? module.ask("paint", "", ...spotNow()) : css(module.call("shown", code));
  const knob = $("knob");
  // The hue slider is the field's width: both have a hue at the same share of it.
  const across = module.call("place_of", spot.hue) * 100;
  knob.style.left = across + "%";
  knob.style.top = module.call("height_of", spot.lightness) * 100 + "%";
  knob.style.background = shown;
  const hue = Math.round(spot.hue) % 360, lightness = Math.round(spot.lightness * 100);
  knob.setAttribute("aria-valuenow", hue);
  knob.setAttribute("aria-valuetext", `${css(code)}, hue ${hue} degrees, lightness ${lightness} percent`);
  if (document.activeElement !== $("hex") || $("hex").getAttribute("aria-invalid") !== "true") {
    if (document.activeElement !== $("hex")) $("hex").value = css(code);
    $("hex").removeAttribute("aria-invalid");
  }
  $("hue").setAttribute("aria-valuetext", `${hue} degrees`);
  $("lightness").setAttribute("aria-valuetext", `${lightness} percent`);
  const values = [across, spot.lightness * 100, module.call("along", spot.strength) * 100];
  ["hue", "lightness", "strength"].forEach((id, which) => {
    $(id).value = values[which];
    $(id).style.setProperty("--track", `linear-gradient(90deg, ${module.ask("track", "", which, ...spotNow())})`);
    $(id).style.setProperty("--at", shown);
  });
  const end = module.call("srgb_end", spot.hue, spot.lightness);
  $("srgb-end").hidden = end >= 0.995;
  $("ends").style.setProperty("--srgb", end);
  $("ends").style.setProperty("--field", module.call("along", 1));
  $("strength").setAttribute("aria-valuetext", `${Math.round(values[2])} percent` +
    ($("srgb-end").hidden ? "" : `, sRGB ends at ${Math.round(end * 100)}`));
}

// The field depends on the strength and the screen alone.
function drawField() {
  const strength = Math.min(1, spot.strength), step = moving ? coarse : 1;
  const key = `${space} ${strength} ${step} ${lentEyes || eyes}`;
  if (fieldDrawn === key) return;
  fieldDrawn = key;
  const [wide, high] = [module.call("field_width"), module.call("field_height")];
  const [width, height] = [wide / step, high / step];
  const pixels = module.bytes(module.call("draw_field", strength, step), width * height * 4);
  if ($("canvas").width !== width || $("canvas").height !== height) {
    $("canvas").width = width;
    $("canvas").height = height;
  }
  const image = space === "srgb" ? new ImageData(pixels, width, height)
    : new ImageData(pixels, width, height, { colorSpace: space });
  $("canvas").getContext("2d", { colorSpace: space }).putImageData(image, 0, 0);

  const line = module.ask("srgb_line", "", strength);
  $("srgb-line").setAttribute("viewBox", `0 0 ${wide} ${high}`);
  for (const path of $("srgb-line").children) path.setAttribute("d", line);
}

// The word for what is beyond that line, away from the knob; not when a sentence says it.
function placeWord(said) {
  const at = (which) => module.call("beyond_at", which, spot.strength, spot.hue, spot.lightness);
  const word = $("srgb-word"), x = at(0);
  word.hidden = said || x < 0;
  if (word.hidden) return;
  word.style.left = `${x * 100}%`;
  word.style.top = `${at(1) * 100}%`;
}

// Takes the space of the screen that the window is on. A canvas keeps its first space, so each
// has its own.
function takeScreen() {
  space = p3Screen.matches && drawsP3 ? "display-p3" : "srgb";
  module.call("show_on", Number(space === "display-p3"));
  $("canvas").replaceWith($("canvas").cloneNode());
  fieldDrawn = "";
  shownColor = -1;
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
  (again.find((each) => each.dataset.at === focused) ?? again[0])?.focus();
}

function drawChips(given) {
  const own = module.call("harmony") === ownHarmony;
  const chips = [{ who: { kind: "seed" }, says: "Your color" },
    { who: { kind: "second" }, says: "Second color", small: own ? "" : "found for you", off: own && "second" }];
  for (const [form, role] of given)
    chips.push({ who: { kind: "role", role, form: Number(form) }, says: words.get(role),
      small: formNames[form], off: `${formNames[form]}.${role}` });
  if (target.kind === "role" && !chips.some((each) => same(each.who, target)))
    chips.push({ who: target, says: words.get(target.role), small: `${formNames[target.form]}, follows` });
  rebuild($("chips"), JSON.stringify([chips, target]), () => chips.map(({ who, says, small, off }) => {
    const button = make("button", { type: "button", "aria-pressed": same(who, target), "data-at": says + small },
      patch(0), says, small ? make("small", {}, small) : "");
    button.onclick = () => aim(who);
    const chip = make("div", { class: "chip" }, button);
    if (off) {
      const remove = make("button", { type: "button", class: "off", "data-at": "off " + off,
        "aria-label": `Take back: ${says} ${small}` }, "\u00d7");
      remove.onclick = () => change(() => module.tell("undo_part", off));
      chip.append(remove);
    }
    return chip;
  }), () => {
    const chosen = $("chips").querySelector("[aria-pressed=true]").parentElement;
    $("chips").scrollLeft = chosen.offsetLeft - ($("chips").clientWidth - chosen.offsetWidth) / 2;
  });
  chips.forEach(({ who }, i) => {
    paint($("chips").children[i].querySelector("i"), colorOf(who));
  });
}

// In one column the row of a part goes with the field, which stays in sight while the part is
// changed.
function placeRow() {
  if (oneColumn.matches) $("mover").append($("role-row"));
  else $("shown").before($("role-row"));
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
      patch(0), role === roles[0] ? words.get(role) : briefs.get(role));
    button.onclick = () => aim({ ...target, role }, part);
    return button;
  }));
  roles.forEach((role, i) => {
    paint($("shades").children[i].querySelector("i"), module.tell("color_of", role, formOf(target)));
  });
  const inForms = target.form === 2 ? [0, 1] : [target.form];
  $("take-back").disabled = !inForms.some((form) => module.tell("is_given", target.role, form));
}

function drawRecipe() {
  const which = module.call("harmony");
  choose("harmony", which);
  document.querySelectorAll("#harmony i").forEach((each, i) => {
    const none = i === ownHarmony && which !== ownHarmony;
    each.classList.toggle("none", none);
    if (none) each.style.background = "";
    else paint(each, module.call("partner", i));
  });
  $("about-harmony").textContent = harmonyWords[which];
  choose("contrast", module.call("high_contrast"));
}

// ---- the previews

function partsOf(form) {
  return [...forms[form].querySelectorAll(`.view[data-view=${view}] .part, .level`)];
}
// The part that shows a role: one that is about it first.
const partFor = (form, role) => partsOf(form).find((each) => each.dataset.roles.split(" ")[0] === role)
  ?? partsOf(form).find((each) => each.dataset.roles.split(" ").includes(role));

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
  for (const each of document.querySelectorAll("[data-color]")) paint(each, Number(each.dataset.color));
}

// ", green-blind" after the name of a picture that is not what most people see.
const seenBy = () => (lentEyes || eyes ? `, ${$("eyes").selectedOptions[0].text.split(" ")[0]}` : "");

function drawPreviews() {
  forms.forEach((form, i) => {
    form.style.cssText = module.ask("style", "", i);
    form.querySelector(".top small").textContent = seenBy();
    for (const each of form.querySelectorAll(".view")) each.hidden = each.dataset.view !== view;
  });
  document.querySelectorAll(".chosen").forEach((each) => each.classList.remove("chosen"));
  if (target.kind === "role") {
    for (const form of target.form === 2 ? [0, 1] : [target.form]) {
      const at = part?.closest("[data-form]") === forms[form] ? part : partFor(form, target.role);
      at?.classList.add("chosen");
    }
  }
  const charted = module.call("charted");
  const lines = charted || members;
  if ($("shown").dataset.lines !== String(lines)) {
    $("shown").dataset.lines = lines;
    drawCharts($("shown"), lines);
  }
  $("members").value = lines;
  $("chart-in").textContent = charted ? "Take them out of the theme" : "Add them to the theme";
  $("series").hidden = view !== "chart";
  for (const each of $("views").children) select(each, each.dataset.view === view);
}
function select(tab, selected) {
  tab.setAttribute("aria-selected", selected);
  tab.tabIndex = selected ? 0 : -1;
  if (selected) $(tab.getAttribute("aria-controls")).setAttribute("aria-labelledby", tab.id);
}

// ---- the notes

function markOf(group) {
  return make("button", { type: "button", class: `mark w${group.weight}`, "aria-label": group.says },
    group.weight === 0 ? "i" : "!");
}
function drawNotes() {
  const found = rows(module.ask("note_list")).map(([form, weight, first, second, says, numbers, who], index) =>
    ({ index, form: Number(form), weight: Number(weight), first, second, says, numbers, who: Number(who), more: 0 }));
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
    : remarks ? `${things(remarks)} to look at`
    : groups.length ? `Nothing to mend, and ${things(groups.length).toLowerCase()} to know`
    : "Everything here can be read and told apart";
  rebuild($("notes"), JSON.stringify([groups]), () => groups.map((group, i) => {
    const more = group.more ? ` And ${group.more} more like it.` : "";
    const mark = make("span", { class: `mark w${group.weight}`, "aria-hidden": "true" }, group.weight === 0 ? "i" : "!");
    const button = make("button", { type: "button", "data-at": i }, mark,
      make("span", {}, group.says, make("small", {}, `In the ${formNames[group.form]} form. ${group.numbers}${more}`)));
    button.onclick = () => openNote(group, button);
    return make("li", {}, button);
  }));
  placeMarks();
}
// The marks stand at their parts. Their places change with the view and the page's width, not
// with a color.
function placeMarks(anew = false) {
  const key = JSON.stringify([view, groups.map(({ form, first, second, weight, says }) => [form, first, second, weight, says])]);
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
  lentEyes = group.who; // what the note warns of is to be seen: until it closes, through those eyes
  drawNow(); // the ways are those of the design as it is
  const [[drawn, ...pair], ...ways] = rows(module.ask("way_list", "", group.index));
  const after = make("figure", { "aria-live": "off" });
  const preview = (colors) => after.replaceChildren(make("figcaption", {}, "After" + seenBy()), sample(drawn, colors));
  preview(ways[0].slice(2));
  const buttons = ways.map(([text, color, ...colors], i) => {
    const button = make("button", { type: "button", class: i === 0 ? "main" : "quiet" }, text);
    button.onpointerenter = button.onfocus = () => preview(colors);
    if (color) button.append(make("span", { class: "to" }, color)), button.prepend(patch(codeOf(color)));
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
  over.showPopover();
  const room = document.documentElement.clientWidth - over.offsetWidth - 12;
  const below = box.bottom + 8 + over.offsetHeight < innerHeight;
  over.style.left = `${Math.max(12, Math.min(room, box.left - 20))}px`;
  over.style.top = `${below ? box.bottom + 8 : Math.max(12, box.top - over.offsetHeight - 8)}px`;
}

// ---- the snippet

// The sheet, which the library writes without a space, a declaration on each line.
function sheet(inOklch = module.call("unrounded")) {
  let deep = 0;
  return module.ask("sheet", "", inOklch).split(/(?<=[{};])/).map((piece) => {
    if (piece.endsWith("}")) deep -= 1;
    const line = "  ".repeat(Math.max(0, deep)) + piece.replace(/:(?=#|oklch|light)/, ": ").replace(/\{$/, " {");
    if (piece.endsWith("{")) deep += 1;
    return line;
  }).join("\n") + "\n";
}

function drawOutput() {
  for (const each of $("outputs").children) select(each, each.dataset.output === output);
  $("pin-row").hidden = output !== "cpp";
  $("pin").checked = module.call("pinned") === 1;
  $("oklch-row").hidden = output !== "css";
  $("oklch").checked = module.call("unrounded") === 1;
  const place = $("output");
  const text = output === "cpp" ? module.ask("snippet", "", 1) : sheet();
  const key = output + text;
  if (place.dataset.key === key) return;
  const bare = (line) => line.replace(/;$/, ""); // the last call of a recipe has the ';'
  const before = place.dataset.key?.startsWith("cpp") ? new Set(place.dataset.key.slice(3).split("\n").map(bare)) : null;
  const seen = new Set();
  // The 24 bits of an oklch() are those of the same line of the other sheet.
  const codes = output === "css" && $("oklch").checked ? sheet(0).match(/#[0-9a-f]{6}/g) : [];
  rebuild(place, key, () => text.trimEnd().split("\n").map((line) => {
    const [part, code] = output === "cpp" ? line.split("\t") : ["", line];
    const words = make("span");
    // A small patch before each color; the pieces between are text.
    for (const piece of code.split(/((?:0x|#)[0-9a-f]{6}\b|oklch\([^)]*\))/)) {
      if (/^(0x|#)[0-9a-f]{6}$/.test(piece)) words.append(patch(codeOf(piece)));
      if (piece.startsWith("oklch(")) words.append(patch(codeOf(codes.shift())));
      words.append(piece);
    }
    const out = make("div", { class: "line" }, words);
    if (part && part !== "seed" && !seen.has(part)) {
      seen.add(part);
      const remove = make("button", { type: "button", "aria-label": `Take back: ${code.trim()}`, title: "Take this line back", "data-at": part }, "\u00d7");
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
  $("copy").textContent = copied ? "Copied" : "Select the text to copy it";
  $("told").textContent = $("copy").textContent;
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
  module.call("refresh", view === "chart" ? members : 0);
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
    const code = module.tell("read_color", $("hex").value.trim());
    if (code < 0) return $("hex").setAttribute("aria-invalid", "true");
    $("hex").removeAttribute("aria-invalid");
    put(code);
    shownColor = -1;
  };
  $("hex").onchange = () => {
    if ($("hex").getAttribute("aria-invalid") === "true") $("hex").value = css(colorOf(target));
    $("hex").removeAttribute("aria-invalid");
    settle();
  };

  $("where").onchange = () => aim({ ...target, form: Number(chosenIn("where")) }, part);
  $("take-back").onclick = () => change(() => {
    module.tell("take_back", target.role, target.form);
    shownColor = -1;
  });
  $("part-done").onclick = () => {
    const at = part ?? document.querySelector(".chosen") ?? $("shown");
    keepInSight(at, () => aim({ kind: "seed" }));
    at.focus({ preventScroll: true });
  };
  oneColumn.addEventListener("change", placeRow);
  $("harmony").onchange = () => change(() => {
    const which = Number(chosenIn("harmony"));
    if (which !== ownHarmony) return module.call("set_harmony", which);
    module.call("set_second", module.call("partner", ownHarmony));
    aim({ kind: "second" });
  });
  $("contrast").onchange = () => change(() => module.call("set_contrast", Number(chosenIn("contrast"))));
  $("pin").onchange = () => change(() => module.call("set_pinned", Number($("pin").checked)));
  $("oklch").onchange = () => change(() => module.call("set_unrounded", Number($("oklch").checked)));

  tabs("views", (tab) => { view = tab.dataset.view; drawNow(); });
  tabs("outputs", (tab) => { output = tab.dataset.output; drawNow(); });
  $("members").onchange = () => change(() => {
    members = Number($("members").value);
    if (module.call("charted")) module.call("set_chart", members);
  });
  $("chart-in").onclick = () => change(() => module.call("set_chart", module.call("charted") ? 0 : members));

  forms.forEach((form, i) => {
    form.onclick = (event) => {
      if (event.target.closest(".mark, .chart")) return;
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
      const all = [...at.closest(".view").querySelectorAll(".part")];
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
  $("say").onbeforetoggle =(event) => {
    if (event.newState !== "closed" || lentEyes === 0) return;
    lentEyes = 0;
    later();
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
  p3Screen.addEventListener("change", () => {
    takeScreen();
    later();
  });
  addEventListener("resize", () => placeMarks(true));
  addEventListener("hashchange", () => {
    notice("");
    if (readAddress()) settle();
  });
}

function stop(error) {
  $("studio").hidden = true;
  $("stopped").hidden = false;
  $("stopped").textContent = `The studio stopped: ${error?.message ?? error}. Load the page again; the address has your theme.`;
}
addEventListener("error", (event) => stop(event.error ?? event.message));
addEventListener("unhandledrejection", (event) => stop(event.reason));

module = await Module.load("./theme_studio.wasm");
const roleNames = rows(module.ask("role_names"));
words = new Map(roleNames);
briefs = new Map(roleNames.map(([role, , brief]) => [role, brief]));
for (let count = 2; count <= 8; ++count) $("members").append(make("option", { value: count }, String(count)));
$("notes-title").tabIndex = -1;
forms = makePreviews($("shown"), words);
takeScreen();
placeRow();
listen();
const linked = readAddress();
$("stopped").hidden = true;
$("studio").hidden = false;
draw();
done.push(module.ask("link"));
if (linked) history.replaceState(null, "", "#" + done[0]);
drawUndo();
