// The search in the page of the libraries. Every word typed must begin a word in a library's name,
// its area, its sentence or its first program.
const $ = (id) => document.getElementById(id);
const begins = (text, word) => new RegExp(`(?<![a-z0-9])${RegExp.escape?.(word)
  ?? word.replace(/[^\w\s]/g, "\\$&")}`).test(text);
const areas = [...document.querySelectorAll(".area")];
const items = areas.flatMap((area) => [...area.querySelectorAll("details")].map((element) => ({
  element,
  ready: Boolean(element.querySelector(".ready")),
  name: element.querySelector("b").textContent.toLowerCase(),
  text: `${area.id} ${element.textContent}`.toLowerCase(),
})));

function find() {
  const words = $("words").value.toLowerCase().split(/\s+/).filter(Boolean);
  let found = 0;
  for (const { element, ready, text } of items) {
    element.hidden = ($("ready").checked && !ready) || !words.every((word) => begins(text, word));
    found += !element.hidden;
  }
  for (const area of areas) {
    area.hidden = !area.querySelector("details:not([hidden])");
    // The names that have a word of the search come before the others.
    const all = items.filter(({ element }) => area.contains(element));
    const first = ({ name }) => words.length > 0 && words.some((word) => name.includes(word)) ? 0 : 1;
    area.append(...all.toSorted((a, b) => first(a) - first(b)).map(({ element }) => element));
  }
  $("found").textContent = words.length || $("ready").checked
    ? found ? `${found} of ${items.length}` : "None has all of these words." : "";
}

$("search").hidden = false;
$("words").addEventListener("input", find);
$("ready").addEventListener("change", find);
find(); // a browser keeps what was typed when the page is loaded again
