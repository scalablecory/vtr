// The routes' section of the first page: a path that is typed goes the way that the router takes,
// in the words that routes.py has for the example. What is read of it, and in which order, is in
// the rows of the picture.
const input = document.getElementById("path"), steps = document.getElementById("steps");
const rows = [...document.querySelectorAll("#lengths tbody tr")];
const fixed = rows.filter((row) => row.dataset.path);
const varied = rows.filter((row) => row.dataset.before);

const mark = (kind, text) => {
  const out = document.createElement(kind);
  out.textContent = text;
  return out;
};
const listed = (some) => some.flatMap((row, i) =>
  [i === 0 ? "" : i === some.length - 1 ? " or " : ", ", mark("code", row.dataset.path)]);

// The row that takes the path, or none; `say` gets each step.
function walk(path, say) {
  let left = fixed.filter((row) => row.dataset.path.length === path.length);
  const long = `${path.length} character${path.length === 1 ? "" : "s"}: `;
  say(long, ...(left.length ? listed(left) : ["no fixed route is as long"]));
  for (let i = 0; left.length > 1; ++i) {
    const place = Number(left[0].dataset.places.split(" ")[i]);
    left = left.filter((row) => row.dataset.path[place] === path[place]);
    say(`character ${place + 1} is `, mark("b", path[place]), ": ",
      ...(left.length ? listed(left) : ["none of them has it there"]));
  }
  if (left.length) {
    const same = left[0].dataset.path === path;
    say(`compared once, as a whole: it is ${same ? "" : "not "}`, mark("code", left[0].dataset.path));
    if (same) return left[0];
  }
  for (const row of varied) {
    const { before, after } = row.dataset; // the kind is a number: routes.py knows no other
    const end = path.indexOf("/", before.length);
    const part = path.slice(before.length, end < 0 ? path.length : end);
    if (!path.startsWith(before)) {
      say("it does not begin with ", mark("code", before));
    } else if (!/^\d+$/.test(part)) {
      say("it begins with ", mark("code", before), ", but no number follows");
    } else if (path.slice(before.length + part.length) !== after) {
      say("it begins with ", mark("code", before), " and a number, and goes on after them");
    } else {
      say("it begins with ", mark("code", before), ", and ", mark("b", part), " is a number");
      return row;
    }
  }
  say("no route is left: 404 Not Found");
  return null;
}

function show() {
  const typed = input.value.trim().replace(/[?#].*/, "");
  const lines = [];
  const found = walk(typed.startsWith("/") ? typed : `/${typed}`, (...words) => {
    const line = document.createElement("li");
    line.append(...words);
    lines.push(line);
  });
  steps.replaceChildren(...lines);
  for (const row of rows) row.classList.toggle("on", row === found);
}
input.readOnly = false;
input.addEventListener("input", show);
show();
