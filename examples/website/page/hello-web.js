// The page of hello-web: a chosen line of the program shows where it is on the recorded screen.
// Without this script the page has the same words, in "What each option does".
import { recording } from "./recording.js";

const $ = (id) => document.getElementById(id);
const glass = $("glass"), dim = $("dim"), answer = $("answer");
const oneColumn = matchMedia("(max-width: 40rem), (max-width: 62rem) and (orientation: portrait)"); // as hello-web.css has it
let chosen = null; // the button of the line that the screen shows

const screen = recording({
  moving: "screen.gif",
  held: () => Boolean(chosen),
  shown: (moves) => {
    $("speed").hidden = false;
    $("speed").classList.toggle("away", !moves);
  },
});

const wordsOf = (line) => [...$(`line-${line.dataset.line}`).childNodes].map((node) => node.cloneNode(true));

function choose(line) {
  chosen?.setAttribute("aria-pressed", "false");
  chosen = line === chosen ? null : line;
  answer.replaceChildren();
  glass.classList.toggle("asked", Boolean(chosen));
  if (chosen) {
    chosen.setAttribute("aria-pressed", "true");
    answer.append(...wordsOf(chosen));
    const { width, height } = dim.viewBox.baseVal;
    const places = chosen.dataset.places.split(";").filter(Boolean).map((place) => place.split(","));
    const holes = places.map(([x, y, w, h]) => `M${x} ${y}h${w}v${h}h-${w}z`).join("");
    dim.firstElementChild.setAttribute("d", places.length ? `M0 0H${width}V${height}H0z${holes}` : "");
  }
  screen.show();
  if (chosen) bringIntoView();
}

// Beside the last lines, or in a low window, the screen or the words under it can be cut: then
// the page moves by as much, and not so far that the chosen line goes. In one column the screen
// stays at the top of the window and the words at its bottom, and the line comes between them.
function bringIntoView() {
  const line = chosen.getBoundingClientRect(), words = $("say").getBoundingClientRect();
  const at = glass.getBoundingClientRect();
  let above = at.top, below = words.bottom - innerHeight, most = Math.min(above, line.top);
  if (oneColumn.matches) {
    above = line.top - at.bottom;
    below = line.bottom - words.top;
    most = line.top - at.height;
  }
  if (above >= 0 && Math.min(below, most) <= 0) return; // all of it is in sight
  const top = above < 0 ? above - 8 : Math.min(below + 8, most - 8);
  scrollBy({ top, behavior: screen.calm ? "auto" : "smooth" });
}

for (const text of document.querySelectorAll(".option")) {
  const button = document.createElement("button");
  button.type = "button";
  button.className = "option";
  button.append(...text.childNodes);
  Object.assign(button.dataset, text.dataset);
  button.setAttribute("aria-pressed", "false");
  // A browser reads the places where a name may break as spaces.
  button.setAttribute("aria-label", button.textContent.trim().replace(/\s+/g, " "));
  button.addEventListener("click", () => choose(button));
  text.replaceWith(button);
  // The words of all lines lie over each other, unseen: there is always room for the longest.
  const words = document.createElement("div");
  words.append(...wordsOf(button));
  $("room").append(words);
}
$("hint").hidden = false;
$("close").addEventListener("click", () => {
  chosen.focus({ preventScroll: true });
  choose(chosen);
});
// At the bottom of the window the words are over the page, but not further down than the program.
new IntersectionObserver((seen) => $("say").classList.toggle("past", !seen.at(-1).isIntersecting))
  .observe(document.querySelector(".machine"));
addEventListener("keydown", (event) => {
  if (event.key === "Escape" && chosen) choose(chosen);
});
