// What a test page imports, as "/_test/page.js", to report to run_page.py.

const wanted = new URLSearchParams(location.search).get("case");
let ran = 0;

// Runs `run`, a part of the test that needs no other part before it. run_page.py's --case asks
// for some of them by a piece of `name`; without it all run.
export async function part(name, run) {
  if (wanted !== null && !name.includes(wanted)) return;
  ran += 1;
  await run();
}

// Ends the test. The first report counts: an error that comes later changes nothing.
export function report(passed, text) {
  if (passed && wanted !== null && ran === 0)
    [passed, text] = [false, `no part of this page is named "${wanted}"`];
  return fetch("/_test/report",
    { method: "POST", body: JSON.stringify({ passed, text, part: wanted !== null }) });
}

// Waits until `is_so()` is true; after `most` milliseconds the test fails, naming `what`.
export async function until(is_so, what, most = 20000) {
  const end = performance.now() + most;
  while (!is_so()) {
    if (performance.now() > end) throw new Error(`waited in vain for ${what}`);
    await new Promise((resolve) => setTimeout(resolve, 5));
  }
}

// Gives the window `page` the widest letters that a system comes with, when the test's address
// ends in "?wide": Verdana, or on Linux DejaVu Sans. The page names its fonts in the properties
// below, and measures on "resize" what depends on them. A machine without such letters fails.
export async function letters(page) {
  if (location.search !== "?wide") return;
  const plain = '"DejaVu Sans", Verdana', code = '"DejaVu Sans Mono", "Courier New"';
  const pen = document.createElement("canvas").getContext("2d");
  const widthIn = (font) => ((pen.font = `100px ${font}`), pen.measureText("the quick brown fox").width);
  if (widthIn(plain) < 1.1 * widthIn('Arial, "Liberation Sans"') || widthIn(code) < 19 * 60) {
    throw new Error("this machine has no wide letters");
  }
  const sheet = new page.CSSStyleSheet();
  sheet.replaceSync(`:root { --letters: ${plain}; --plain: ${plain}; --sign: ${plain}; --code: ${code} }`);
  page.document.adoptedStyleSheets = [...page.document.adoptedStyleSheets, sheet];
  page.dispatchEvent(new page.Event("resize"));
  await new Promise((done) => page.requestAnimationFrame(() => page.requestAnimationFrame(done)));
}

addEventListener("error", (event) => {
  report(false, `${event.message} (${event.filename}:${event.lineno})`);
});
addEventListener("unhandledrejection", (event) => {
  report(false, String(event.reason?.stack ?? event.reason));
});
