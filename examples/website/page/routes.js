// The routes' section of the first page: how the server finds the route of a path that is typed,
// in the words that routes.py has for the example. The steps are for a visitor: none is false,
// and what the server does besides (libraries/net/web, detail/match.hpp) is left out. Which
// character is looked at is in the rows of the table, which routes_test.py holds against the
// router's own.
const input = document.getElementById("path"), steps = document.getElementById("steps");
const rows = [...document.querySelectorAll("#lengths tbody tr")];
const fixed = rows.filter((row) => row.dataset.path);
const varied = rows.filter((row) => row.dataset.before);
const shortest = Math.min(...varied.map(({ dataset }) => `${dataset.before}0${dataset.after}`.length));

const mark = (kind, text) => {
  const out = document.createElement(kind);
  out.textContent = text;
  return out;
};
const listed = (names) => names.flatMap((name, i) =>
  [i === 0 ? "" : i === names.length - 1 ? " or " : ", ", mark("code", name)]);
const paths = (some) => listed(some.map((row) => row.dataset.path));
const texts = (row, kind) => [...row.querySelectorAll(`span ${kind}`)].map((each) => each.textContent);
const methods = (row) => texts(row, "i"); // marked where they tell two routes apart
const answered = (row) => methods(row).length
  ? methods(row).flatMap((method, i) =>
    [i ? ", " : "", mark("b", method), i ? " by " : " is answered by ", mark("code", texts(row, "b")[i])])
  : ["answered by ", ...listed(texts(row, "b"))];
const missing = "404 Not Found";

// The row that takes the path, or undefined; `say` gets each step.
function walk(path, say) {
  const near = varied.find(({ dataset }) => path.startsWith(dataset.before) && path.endsWith(dataset.after));
  if (near) {
    const { before, after } = near.dataset; // the part is a number: routes.py knows no other kind
    const part = path.slice(before.length, path.length - after.length), number = /^\d+$/.test(part);
    say(mark("code", path), " begins with ", mark("code", before), ...(after ? [" and ends with ", mark("code", after)] : []));
    if (number) say(mark("b", part), " is a number: found, ", ...answered(near));
    else say(...(part ? [mark("b", part), " is not a number: "] : ["no number follows: "]), missing);
    return number ? near : undefined;
  }
  let left = fixed.filter((row) => row.dataset.path.length === path.length);
  const long = `${path.length} character${path.length === 1 ? "" : "s"}`;
  const kind = path.length < shortest ? "" : "fixed "; // the routes with a number can have the others' lengths
  if (left.length === 1) {
    const [only] = left, same = only.dataset.path === path;
    const alone = [mark("code", path), ` is the only ${kind}path with ${long}`];
    if (same && methods(only).length) {
      say(...alone);
      say(...answered(only));
    } else if (same) say(...alone, ": found, ", ...answered(only));
    else say(`the only ${kind}path with ${long} is `, mark("code", only.dataset.path), `: ${missing}`);
    return same ? only : undefined;
  }
  say(mark("code", path), ` has ${long}: `, ...(left.length ? paths(left) : [`no ${kind}path has that length`]));
  for (let i = 0; left.length > 1; ++i) {
    const place = Number(left[0].dataset.places.split(" ")[i]);
    const none = left.length === 2 ? "neither" : "none of them";
    left = left.filter((row) => row.dataset.path[place] === path[place]);
    say(`character ${place + 1} is `, mark("b", path[place]), ": ", ...(left.length ? paths(left) : [none]));
  }
  if (left[0]?.dataset.path === path) {
    say("found: ", ...answered(left[0]));
    return left[0];
  }
  say(...(left.length ? [mark("code", path), " is not ", ...paths(left), ": "] : []), missing);
  return undefined;
}

function show() {
  const lines = [];
  const say = (...words) => {
    const line = document.createElement("li");
    line.append(...words);
    lines.push(line);
  };
  const typed = input.value.trim().replace(/^(?!\/)/, "/");
  let path = new URL(`http://a${typed}`).pathname; // as a browser sends it
  if (/[^!-~]/.test(typed)) say(mark("code", typed), " is sent as ", mark("code", path));
  // The router decodes the escapes of letters, digits and -._~ (RFC 3986, section 2.3).
  const escapes = [];
  path = path.replace(/%([0-9a-f]{2})/gi, (escape, code) => {
    const char = String.fromCharCode(parseInt(code, 16));
    if (!/[\w.~-]/.test(char)) return escape;
    escapes.push(escapes.length ? ", " : "", mark("code", escape), " is ", mark("b", char));
    return char;
  });
  if (escapes.length) say(...escapes, ": ", mark("code", path));
  const found = walk(path, say);
  steps.replaceChildren(...lines);
  for (const row of rows) row.classList.toggle("on", row === found);
}

// Paths to try: a fixed one, one with a route for each method, and one with a part that varies.
const examples = document.createElement("p");
examples.className = "examples";
examples.append("For example ");
const { before, after } = varied[0].dataset;
const twice = fixed.filter((row) => methods(row).length).slice(0, 1).map((row) => row.dataset.path);
for (const path of [input.value, ...twice, `${before}42${after}`]) {
  const button = mark("button", path);
  button.type = "button";
  button.addEventListener("click", () => {
    input.value = path;
    show();
  });
  examples.append(button);
}
input.parentElement.after(examples);
input.readOnly = false;
input.addEventListener("input", show);
show();
