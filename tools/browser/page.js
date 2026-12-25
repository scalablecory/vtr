// What a test page imports, as "/_test/page.js", to report to run_page.py.

// Ends the test. The first report counts: an error that comes later changes nothing.
export function report(passed, text) {
  return fetch("/_test/report", { method: "POST", body: JSON.stringify({ passed, text }) });
}

// Waits until `is_so()` is true; after `most` milliseconds the test fails, naming `what`.
export async function until(is_so, what, most = 20000) {
  const end = performance.now() + most;
  while (!is_so()) {
    if (performance.now() > end) throw new Error(`waited in vain for ${what}`);
    await new Promise((resolve) => setTimeout(resolve, 5));
  }
}

addEventListener("error", (event) => {
  report(false, `${event.message} (${event.filename}:${event.lineno})`);
});
addEventListener("unhandledrejection", (event) => {
  report(false, String(event.reason?.stack ?? event.reason));
});
