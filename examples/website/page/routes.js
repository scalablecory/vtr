// The routes' section of hello-web's page: how the server finds the route of a path that is typed,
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
  // A long name breaks where tree.py lets it.
  out.append(...text.split(/(?<=::|\(|_|\w\/)(?=\w)/).flatMap((piece, i) =>
    (i ? [document.createElement("wbr"), piece] : [piece])));
  return out;
};
const listed = (names) => names.flatMap((name, i) =>
  [i === 0 ? "" : i === names.length - 1 ? " or " : ", ", mark("code", name)]);
const paths = (some) => listed(some.map((row) => row.dataset.path));
const texts = (row, kind) => [...row.querySelectorAll(`span ${kind}`)].map((each) => each.textContent);
const deciders = (row) => texts(row, "i"); // the marked methods or types of a path with two routes
// Says what answers the path of the row, in the step that `before` begins.
const answer = (row, say, ...before) => {
  const words = deciders(row), [first, ...others] = texts(row, "b");
  if (!words.length) say(...before, "answered by ", mark("code", first));
  else say(...before, mark("b", words[0]), " is answered by ", mark("code", first),
    ...others.flatMap((other, i) => [", ", mark("b", words[i + 1]), " by ", mark("code", other)]));
};
const missing = "404 Not Found";

// The row that takes the path, or undefined; `say` gets each step.
function walk(path, say) {
  const near = varied.find(({ dataset }) => path.startsWith(dataset.before) && path.endsWith(dataset.after));
  if (near) {
    const { before, after } = near.dataset; // the part is a number: routes.py knows no other kind
    const part = path.slice(before.length, path.length - after.length), number = /^\d+$/.test(part);
    say(mark("code", path), " begins with ", mark("code", before), ...(after ? [" and ends with ", mark("code", after)] : []));
    if (number) answer(near, say, mark("b", part), " is a number: found, ");
    else say(...(part ? [mark("b", part), " is not a number: "] : ["no number follows: "]), missing);
    return number ? near : undefined;
  }
  let left = fixed.filter((row) => row.dataset.path.length === path.length);
  const long = `${path.length} character${path.length === 1 ? "" : "s"}`;
  const kind = path.length < shortest ? "" : "fixed "; // the routes with a number can have the others' lengths
  if (left.length === 1) {
    const [only] = left, same = only.dataset.path === path;
    const alone = [mark("code", path), ` is the only ${kind}path with ${long}, and it matches`];
    if (same && deciders(only).length) {
      say(...alone);
      answer(only, say);
    } else if (same) answer(only, say, ...alone, ": ");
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
    answer(left[0], say, "the whole path matches: ");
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

// Paths to try: a fixed one, one with a route for each method, and one with a number that varies.
const examples = document.createElement("p");
examples.className = "examples";
examples.append("For example ");
const { before, after } = varied[0].dataset;
const twice = fixed.filter((row) => /^[A-Z]+$/.test(deciders(row)[0])).slice(0, 1).map((row) => row.dataset.path);
for (const path of [input.value, ...twice, `${before}42${after}`]) {
  const button = document.createElement("button");
  button.textContent = path;
  button.type = "button";
  button.addEventListener("click", () => {
    input.value = path;
    show();
  });
  examples.append(button);
}
input.parentElement.after(examples);
input.readOnly = false;
input.labels[0].textContent = "Try a path"; // without this script the page shows one, and takes none
input.addEventListener("input", show);
show();
