// The page of hello-web: a chosen line of the program shows where it is on the recorded screen.
// Without this script the page has the same words, in "What each option does".
import { recording } from "./recording.js";

const $ = (id) => document.getElementById(id);
const glass = $("glass"), dim = $("dim"), answer = $("answer"), underGlass = answer.nextElementSibling;
const oneColumn = matchMedia("(max-width: 40rem), (max-width: 62rem) and (orientation: portrait)"); // as hello-web.css has it
let chosen = null; // the button of the line that the screen shows

const screen = recording({
  moving: "screen.gif",
  held: () => Boolean(chosen),
  shown: (moves) => { $("speed").hidden = !moves; },
});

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
  screen.show();
  if (chosen && !oneColumn.matches) bringIntoView();
}

// Beside the last lines, or in a low window, the screen or the words under it can be cut: then
// the page moves by as much, and not so far that the chosen line goes.
function bringIntoView() {
  const above = glass.getBoundingClientRect().top - 8;
  const below = answer.getBoundingClientRect().bottom + 8 - innerHeight;
  const top = above < 0 ? above : Math.min(below, above, chosen.getBoundingClientRect().top - 8);
  if (above < 0 || top > 0) scrollBy({ top, behavior: screen.calm ? "auto" : "smooth" });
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
oneColumn.addEventListener("change", placeAnswer);
addEventListener("keydown", (event) => {
  if (event.key === "Escape" && chosen) choose(chosen);
});
