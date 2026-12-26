// What a test page imports, as "/_test/page.js", to report to run_page.py.
import { dress } from "./letters.js";

const asked = new URLSearchParams(location.search), wanted = asked.get("case"), runner = asked.has("runner");
let ran = 0, dressed = false;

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
  if (passed && runner && !dressed) [passed, text] = [false, "no page had the runner's letters"];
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

// Gives the window `page` the letters of GitHub's runner (letters.js), when the test's address has
// "runner" among its parameters. Such a test calls this for each page that it opens, and fails when
// it never does.
export async function letters(page) {
  if (!runner) return;
  await dress(page);
  dressed = true;
}

addEventListener("error", (event) => {
  report(false, `${event.message} (${event.filename}:${event.lineno})`);
});
addEventListener("unhandledrejection", (event) => {
  report(false, String(event.reason?.stack ?? event.reason));
});
