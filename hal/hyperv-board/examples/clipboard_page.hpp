// The page of clipboard.hpp. The text on it comes from anybody in the network, so nothing of it is
// ever read as HTML: the page makes text nodes of it, and links of what begins with http:// or
// https:// and nothing else. tests/browser/clipboard_test.html opens it in a browser.
#pragma once

#include <string_view>

inline constexpr std::string_view clipboard_page = R"html(<!DOCTYPE html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Clipboard</title>
<style>
:root { color-scheme: light dark; font: 1rem/1.5 system-ui, sans-serif }
body { max-width: 44rem; margin: 2rem auto; padding: 0 1rem }
h1 { font-size: 1.4rem }
h2 { font-size: 1rem; margin: 2rem 0 .5rem }
#shown, textarea { box-sizing: border-box; width: 100%; min-height: 7rem; margin: 0; padding: .75rem;
  border: 1px solid GrayText; border-radius: .4rem; font: 1rem/1.5 ui-monospace, monospace }
#shown { white-space: pre-wrap; overflow-wrap: anywhere }
textarea { resize: vertical }
button { font: inherit; padding: .4rem 1rem; margin-top: .5rem }
#state { min-height: 1.5rem }
</style>
<h1>Clipboard</h1>
<p>Everybody in this network can read and change it.</p>
<h2 id="there">On the clipboard</h2>
<div id="shown" role="region" aria-labelledby="there" tabindex="0"></div>
<button id="copy">Copy</button>
<h2><label for="mine">Put another text there</label></h2>
<textarea id="mine"></textarea>
<button id="put">Put</button>
<p id="state" role="status"></p>
<script>
const at = (id) => document.getElementById(id);
const say = (text) => { if (at("state").textContent !== text) at("state").textContent = text; };
let text = null, away = false;

// An address without what the sentence around it put at its end.
function address(found) {
  let end = found.length, spare = 0; // ")" without a "("
  for (const each of found) spare += (each === ")") - (each === "(");
  for (; end > 0; end--) {
    const last = found[end - 1];
    if (last === ")" ? spare <= 0 : !/(?![/_#%&@*-])\p{P}/u.test(last)) break;
    spare -= (last === ")") - (last === "(");
  }
  return found.slice(0, end);
}
// A link shows where it goes: one with letters that look like others or turn the line around, or
// with a name before an @, stays text.
const honest = /^https?:\/\/[\w.:[\]-]+([/?#][!-~]*)?$/;

function show(now) {
  if (now === text) return;
  text = now;
  const parts = now.split(/(\bhttps?:\/\/[^\s<>"]+)/); // each second one may be a link
  at("shown").replaceChildren(...parts.flatMap((part, i) => {
    const to = i % 2 === 0 ? "" : address(part);
    if (!honest.test(to)) return [part];
    const link = document.createElement("a");
    [link.href, link.textContent, link.rel, link.target, link.dir] = [to, to, "noreferrer", "_blank", "ltr"];
    return [link, part.slice(to.length)];
  }));
}

async function look() {
  try {
    const answer = await fetch("/text", { signal: AbortSignal.timeout(4000) });
    if (!answer.ok) throw answer.status;
    show((await answer.json()).text);
    if (away) say("");
    away = false;
  } catch {
    away = true;
    say("The clipboard does not answer. Trying again.");
  }
}

async function put() {
  const mine = at("mine").value, body = JSON.stringify({ text: mine.toWellFormed() });
  try {
    const answer = await fetch("/text", { method: "PUT", body, headers: { "Content-Type": "application/json" },
      signal: AbortSignal.timeout(10000) });
    say(answer.ok ? "It is there." : answer.status === 413 ? "That text is too long." : `It was refused (${answer.status}).`);
    if (answer.ok && at("mine").value === mine) at("mine").value = ""; // not what was typed since
  } catch {
    say("The clipboard does not answer. Your text is not there.");
  }
  await look();
}

function copy() { // navigator.clipboard is for https alone
  getSelection().selectAllChildren(at("shown"));
  say(document.execCommand("copy") ? "Copied." : "Select the text and copy it.");
}

at("put").onclick = put;
at("copy").onclick = copy;
(async () => {
  for (;;) {
    await look();
    await new Promise((done) => setTimeout(done, 2000));
  }
})();
</script>
</html>
)html";
