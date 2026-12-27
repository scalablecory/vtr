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

// Ends the test. The first report counts: an error that comes later (said.js) changes nothing. One
// that failed names what did not arrive.
export function report(passed, text) {
  if (passed && wanted !== null && ran === 0)
    [passed, text] = [false, `no part of this page is named "${wanted}"`];
  if (passed && runner && !dressed) [passed, text] = [false, "no page had the runner's letters"];
  if (!passed) text = [text, ...lacks(window)].join("\n");
  return send({ passed, text, part: wanted !== null });
}

// Gives the server `report`, again when its connection was lost, as happens on a busy machine: of
// two that arrive the server keeps the first. said.js, which can import nothing, has its own.
export async function send(report) {
  const failure = window[Symbol.for("vtr failure")]; // on its way (said.js)
  if (failure) await failure;
  for (let left = 5; ; left -= 1) {
    try {
      return await fetch("/_test/report", { method: "POST", body: JSON.stringify(report) });
    } catch (error) {
      if (left === 0) throw error;
      await new Promise((resolve) => setTimeout(resolve, 100));
    }
  }
}

// What the frames of `page` are still loading, or asked for and did not get: a file whose connection
// was lost, as happens on a busy machine, is no fault of the page.
export function lacks(page) {
  return Array.from(page.frames).flatMap((frame) => {
    let entries;
    try {
      entries = frame.performance.getEntriesByType("resource");
    } catch {
      return []; // a frame that nobody may look into
    }
    const lost = entries.filter(({ name, responseStatus }) => name.startsWith("http") && (responseStatus === 0 || responseStatus >= 400));
    return [
      ...frame.document.readyState === "complete" ? [] : [`${frame.location.pathname} was still loading`],
      ...lost.map(({ name, responseStatus }) => `${new URL(name).pathname} did not arrive (${responseStatus || "no answer"})`),
      ...lacks(frame),
    ];
  });
}

// Waits until `is_so()` is true; after `most` milliseconds the test fails, naming `what`, and what
// did not arrive.
export async function until(is_so, what, most = 20000) {
  const end = performance.now() + most;
  while (!is_so()) {
    if (performance.now() > end) throw new Error([`waited in vain for ${what}`, ...lacks(window)].join("; "));
    await new Promise((resolve) => setTimeout(resolve, 5));
  }
}

// Whether the element `each` is drawn: no `hidden`, `display` or `visibility` of its own or of what
// is around it says otherwise. It may be beyond the window.
export const isSeen = (each) => each.checkVisibility({ visibilityProperty: true });

// Whether `each` is drawn and stands in its window from its top to its bottom. One that is not
// drawn has a box of zeros, which is inside of every window.
export function inSight(each) {
  const { top, bottom } = each.getBoundingClientRect();
  return isSeen(each) && top >= 0 && bottom <= each.ownerDocument.defaultView.innerHeight;
}

// Whether a finger that lands `off` pixels over or under the middle of `each` still presses it. It
// has to be in the window: nothing is pressed beyond that.
export function reached(each, off = 14) {
  const { left, right, top, bottom } = each.getBoundingClientRect();
  return [-off, off].every((by) => each.contains(each.ownerDocument.elementFromPoint((left + right) / 2, (top + bottom) / 2 + by)));
}

// Gives the window `page` the letters of GitHub's runner (letters.js), when the test's address has
// "runner" among its parameters. Such a test calls this for each page that it opens, and fails when
// it never does.
export async function letters(page) {
  if (!runner) return;
  await dress(page);
  dressed = true;
}

// Whether what a person presses pushes the rest of a page about. `acts` are [name, own, press]: each
// is pressed in turn, at each width of the frame that has the page, and may change what it is about,
// the elements that the selector `own` takes; nothing beside those or below them may move. Gives a
// text for each act after which something did, with the first thing that moved.
export async function pushes(frame, acts, widths = [1920, 1280, 1040, 960, 700, 480, 404, 390, 360, 320]) {
  const page = frame.contentWindow, out = [];
  const drawn = () => new Promise((done) => page.requestAnimationFrame(() => page.requestAnimationFrame(done)));
  for (const wide of widths) {
    frame.style.width = `${wide}px`;
    await drawn();
    for (const [name, own, press] of acts) {
      const moved = stands(page, own), at = page.scrollY;
      press();
      await drawn();
      page.scrollTo({ top: at, behavior: "instant" }); // it may have brought something into sight
      const what = moved();
      if (what) out.push(`${wide} wide, ${name}: ${what}`);
    }
  }
  return out;
}

// Remembers where everything stands on the window `page`. The function that it gives says what
// begins more than a pixel from there now, the first thing alone, or "".
function stands(page, own) {
  const place = (each) => {
    const { left, top } = each.getBoundingClientRect();
    return [left + page.scrollX, top + page.scrollY];
  };
  const before = [...page.document.querySelectorAll("body *")]
    .filter((each) => each.localName !== "wbr" && isSeen(each) && !each.closest(own) && !each.parentElement.closest("svg"))
    .map((each) => [each, place(each)]);
  return () => {
    for (const [each, was] of before) {
      if (!each.isConnected || !isSeen(each)) continue;
      const by = place(each).map((now, i) => Math.round(now - was[i]));
      if (by.every((far) => Math.abs(far) <= 1)) continue;
      return `${each.id || `${each.localName} "${each.textContent.trim().slice(0, 20)}"`} by ${by}`;
    }
    return "";
  };
}
