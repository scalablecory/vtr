// What a test page's window says when something fails, for run_page.py, which puts this script first
// into the page: also a page whose own script does not parse has it. The first report counts.
{
  // Tried again `left` times when the connection was lost. It never fails: that would be an error
  // of the page, which this script would report.
  const post = async (path, value, left = 0) => {
    const sent = await fetch(path, { method: "POST", body: JSON.stringify(value) }).catch(() => null);
    if (sent || left === 0) return;
    await new Promise((resolve) => setTimeout(resolve, 100));
    await post(path, value, left - 1);
  };
  // What did not arrive stands with the error, which may come of it. The module that knows it can
  // still be on its way when a page fails as it starts: the failure waits for it, while page.js,
  // which reports the page's own news, waits for the failure, so the failure counts first.
  const page = import("/_test/page.js").catch(() => null);
  // A failure that is sent again is before what the page reports meanwhile: page.js waits for it.
  const fail = (text) => (window[Symbol.for("vtr failure")] ??= page.then((there) => {
    const lacks = there ? there.lacks(window).filter((each) => !text.includes(each)) : [];
    return post("/_test/report", { passed: false, text: [text, ...lacks].join("\n") }, 5);
  }));

  // What was thrown, by its own words: the event has only "Uncaught " for an error that belongs to
  // a frame in which no script may run.
  const told = (error) => {
    if (error === undefined || error === null) return "a script was ended without a word";
    const { name, message, stack } = Object(error);
    const said = name === undefined && message === undefined ? String(error) : `${name}: ${message}`;
    return !stack ? said : String(stack).includes(message) ? String(stack) : `${said}\n${stack}`;
  };

  // An element that lacks its file tells only those that listen on the way down to it.
  addEventListener("error", (event) => {
    const { target, message, filename, lineno, error } = event;
    if (target instanceof HTMLScriptElement)
      fail(`the script ${target.src || "of the page"}, or one that it imports, did not load`);
    if (target !== window) return;
    fail(`${/^(Uncaught)?\s*$/.test(message) ? "an error" : message} (${filename}:${lineno})\n${told(error)}`);
  }, true);
  addEventListener("unhandledrejection", (event) => fail(told(event.reason)));

  // Shown when no report comes.
  const error = console.error;
  console.error = (...words) => {
    post("/_test/said", words.map((each) => each instanceof Error ? told(each) : String(each)).join(" "));
    error.apply(console, words);
  };
}
