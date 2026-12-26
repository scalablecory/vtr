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
const answered = (row) => ["answered by ", ...listed([...row.querySelectorAll("b")].map((each) => each.textContent))];
const missing = "404 Not Found";

// The row that takes the path, or undefined; `say` gets each step.
function walk(path, say) {
  let left = fixed.filter((row) => row.dataset.path.length === path.length);
  say(mark("code", path), ` has ${path.length} character${path.length === 1 ? "" : "s"}: `,
    ...(left.length ? paths(left) : [`no ${path.length < shortest ? "route" : "fixed path"} has that length`]));
  for (let i = 0; left.length > 1; ++i) {
    const place = Number(left[0].dataset.places.split(" ")[i]);
    const none = left.length === 2 ? "neither" : "none of them";
    left = left.filter((row) => row.dataset.path[place] === path[place]);
    say(`character ${place + 1} is `, mark("b", path[place]), ": ", ...(left.length ? paths(left) : [none]));
  }
  if (left[0]?.dataset.path === path) {
    say("the same: ", ...answered(left[0]));
    return left[0];
  }
  const near = varied.find(({ dataset }) => path.startsWith(dataset.before) && path.endsWith(dataset.after));
  if (!near) {
    say(left.length ? "not the same: " : "", missing);
    return undefined;
  }
  if (left.length) say("not the same");
  const { before, after } = near.dataset; // the part is a number: routes.py knows no other kind
  const part = path.slice(before.length, path.length - after.length), number = /^\d+$/.test(part);
  say("it begins with ", mark("code", before), ...(part ? [number ? ", and " : ", but ", mark("b", part)] : []),
    !part ? ", but no number follows: " : number ? " is a number: " : " is not a number: ",
    ...(number ? answered(near) : [missing]));
  return number ? near : undefined;
}

function show() {
  const lines = [];
  const say = (...words) => {
    const line = document.createElement("li");
    line.append(...words);
    lines.push(line);
  };
  let path = new URL(`http://a${input.value.trim().replace(/^(?!\/)/, "/")}`).pathname; // as a browser sends it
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

// Paths to try: a fixed one, one with a part that varies, and one that no route has.
const examples = document.createElement("p");
examples.className = "examples";
examples.append("For example ");
const { before, after } = varied[0].dataset;
for (const path of [input.value, `${before}42${after}`, "/nope"]) {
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
