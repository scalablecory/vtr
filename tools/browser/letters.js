// The letters of the machine that publishes the website, GitHub's ubuntu-24.04, given to a page in
// any browser: "/_test/letters.js", for a test (page.js) and for a picture (look.py).

// What Chrome there finds for the names in a page's lists; it has none of the others. system-ui is
// fontconfig's sans, DejaVu Sans. sans-serif is Chrome's own setting, Arial, for which that machine
// has Liberation Sans, whose letters are as wide. The files of DejaVu come from this system
// (run_page.py), since a browser on Windows has none.
const sans = '"DejaVu Sans"', mono = '"DejaVu Sans Mono"', arial = '"Liberation Sans", Arial';
const found = {
  "system-ui": sans, "dejavu sans": sans, "dejavu sans mono": mono, monospace: mono,
  "sans-serif": arial, "liberation sans": arial, arial,
};
const files = [
  ["DejaVu Sans", "400", "DejaVuSans.ttf"], ["DejaVu Sans", "700", "DejaVuSans-Bold.ttf"],
  ["DejaVu Sans Mono", "400", "DejaVuSansMono.ttf"], ["DejaVu Sans Mono", "700", "DejaVuSansMono-Bold.ttf"],
];
const names = (list) => list.split(",").map((each) => each.trim().replace(/^["']|["']$/g, "").toLowerCase());
let bytes;

function there(list) {
  const first = names(list).find((name) => name in found);
  if (!first) throw new Error(`the runner has none of the fonts ${list}`);
  return found[first];
}

// A list of fonts stands in font-family, or in a property of the page's own.
function rewrite(rules) {
  for (const { style, cssRules } of rules) {
    for (const name of [...style ?? []]) {
      const list = style.getPropertyValue(name);
      if (name === "font-family" ? list && !/^(inherit|var\(.*)$/.test(list) : name.startsWith("--") && /,\s*(sans-serif|monospace)\s*$/.test(list)) {
        style.setProperty(name, there(list), style.getPropertyPriority(name));
      }
    }
    if (cssRules) rewrite(cssRules);
  }
}

// The rules of a style sheet. Those of one that did not arrive cannot be read, which the browser
// tells as if they were forbidden.
function rules(sheet) {
  try {
    return sheet.cssRules;
  } catch (error) {
    throw new Error(`the style sheet ${sheet.href ?? "in the page"} cannot be read, as one that did not arrive: ${error.name}: ${error.message}`);
  }
}

// Gives them to the window `page`, whose style sheets have loaded. It hears "resize" then, since a
// page may have measured its words before.
export async function dress(page) {
  bytes ??= Promise.all(files.map(async ([, , file]) => {
    const answer = await fetch(`/_test/letters/${file}`);
    if (!answer.ok) throw new Error(`this system has no ${file} (Ubuntu's fonts-dejavu-core)`);
    return answer.arrayBuffer();
  }));
  const each = await bytes, { document } = page;
  await Promise.all(files.map(([family, weight], i) => {
    const face = new page.FontFace(family, each[i], { weight });
    document.fonts.add(face);
    return face.load();
  }));
  for (const sheet of [...document.styleSheets, ...document.adoptedStyleSheets]) rewrite(rules(sheet));
  const wordless = "input:is([type=range], [type=checkbox], [type=radio], [type=file])";
  for (const element of document.querySelectorAll(`body, body *:not(${wordless})`)) {
    const list = page.getComputedStyle(element).fontFamily;
    if (!list.startsWith(there(list))) throw new Error(`<${element.localName}> has other letters: ${list}`);
  }
  page.dispatchEvent(new page.Event("resize"));
  await new Promise((done) => page.requestAnimationFrame(() => page.requestAnimationFrame(done)));
}
