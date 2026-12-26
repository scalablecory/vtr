// The routes' section of the first page: a path that is typed goes the way that the router takes
// (libraries/net/web, detail/match.hpp), in the words that routes.py has for the example. A step
// says what the router does there, and nothing that it does not do. What is read of a path, and in
// which order, is in the rows of the picture, which routes_test.py compares with the router's table.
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
  say(long, ...(left.length ? listed(left) : ["no fixed path has this length, so none is compared"]));
  for (let i = 0; left.length > 1; ++i) {
    const place = Number(left[0].dataset.places.split(" ")[i]);
    const none = left.length === 2 ? "neither" : "none of them";
    left = left.filter((row) => row.dataset.path[place] === path[place]);
    say(`character ${place + 1} is `, mark("b", path[place]), ": ",
      ...(left.length ? listed(left) : [none]));
  }
  if (left.length) {
    const same = left[0].dataset.path === path;
    say(`compared once, as a whole: it is ${same ? "" : "not "}`, mark("code", left[0].dataset.path));
    if (same) return found(left[0], say);
  }
  for (const [i, { dataset }] of varied.entries()) {
    say(i === 0 ? "no fixed path fits. That leaves " : "next: ",
      mark("code", dataset.before + dataset.part + dataset.after), ", whose part in braces varies");
    if (path.length < Number(dataset.least))
      say("too short for it: ", mark("code", dataset.before), ` alone has ${dataset.least} characters`);
    else if (sections(path, dataset, say))
      return found(varied[i], say);
  }
  say("no route takes the path: 404 Not Found");
  return null;
}

function found(row, say) {
  say("found: answered by ", ...[...row.querySelectorAll("b")].flatMap((each, i) =>
    [i === 0 ? "" : " or ", mark("code", each.textContent)]));
  return row;
}

// Whether the path is that of a route with one part that varies, a number (routes.py knows no
// other kind).
function sections(path, { before, part, after }, say) {
  const begins = path.startsWith(before);
  say("section 1, ", mark("code", before), `: compared, the path ${begins ? "begins" : "does not begin"} with it`);
  if (!begins) return false;
  const [value] = /^\d*/.exec(path.slice(before.length)), rest = path.slice(before.length + value.length);
  say("section 2, ", mark("code", part), ", a number: ",
    ...(value ? [mark("b", value)] : rest ? [mark("b", rest[0]), " is not a digit"] : ["nothing is left to read"]));
  if (!value) return false;
  const same = rest === after;
  if (after) say("section 3, ", mark("code", after), `: compared, the path ${same ? "ends" : "does not end"} with it`);
  else say("the end: ", ...(same ? ["nothing follows"] : ["the path goes on with ", mark("code", rest)]));
  return same;
}

// The escapes that the router decodes: those of letters, digits and -._~ (RFC 3986, section 2.3).
const decoded = (path) => path.replace(/%([0-9a-f]{2})/gi, (escape, code) => {
  const char = String.fromCharCode(parseInt(code, 16));
  return /[\w.~-]/.test(char) ? char : escape;
});

function show() {
  const typed = input.value.trim().replace(/^(?!\/)/, "/"), lines = [];
  const say = (...words) => {
    const line = document.createElement("li");
    line.append(...words);
    lines.push(line);
  };
  let path = new URL(`http://a${typed}`).pathname; // as a browser sends it
  if (path !== typed.replace(/[?#].*/, "")) say("a browser sends it as ", mark("code", path));
  // Here a path with a % fits no route as it is: no text of a route has one, and no number.
  if (path.includes("%")) {
    const plain = decoded(path);
    say("with a % in it, no route fits. So once more, with the escapes of letters and digits decoded",
      ...(plain === path ? [", though there are none"] : [": ", mark("code", plain)]));
    path = plain;
  }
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
