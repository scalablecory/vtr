# Self-review: usage-formats, json-cut-number and crypto-safer

- Date: 2026-12-24. One review for the rest of the branch `usage-formats`, as the lead
  asked:
  - phase 12l's guides for `json`, `uri`, `field-coding` and `web-json` (merged earlier);
  - `json-cut-number`: a number cut off by the end of the text is not handed out (merged);
  - `crypto-safer`: Ed25519 refuses public keys of small order, and a dropped answer of a
    crypto or random call warns, merged as c83d4c85d;
  - the guides for `crypto`, `x509` and `x509-crypto`: not merged when this was written.
- The lead's notes: the image sizes in the README and `quic`'s dropped `fill` went to the
  Linux lead. People whose gender is not known are "they".

## Process

- **Readers who had not written the page found what mattered.** Each guide had a
  newcomer, who had only the page and wrote a program from it, and then a reader with
  the code. For the three security libraries the newcomers' four programs compiled at
  once. The readers with the code then found 14 points in `crypto`, 23 in `x509` and 19
  in `x509-crypto`. A page can be easy to follow and wrong.
- **The worst of those was in a program, not in prose.** `x509_first.cpp` called a
  certificate made the same day "NOT GOOD", since it compared dates and not moments. Its
  output was recorded and its test passed. A recorded output shows that a program did not
  change, not that it is right.
- **I should have written the attack first in each security example.** The forged case in
  `x509_server.cpp` came only after a reader asked for it. For a library that answers
  "is this genuine", the example with a forgery is the first one to write.
- The two defect batches between the guides were right to be batches of their own: the
  guide showed the hole (a key of small order makes a signature good for any text), and
  the fix landed before the guide that would have had to warn of it.
- The intent review came last and had no findings. It read one number better than the 23
  points of the reader before it: "21" that looked like a total and was not. Asking of
  each number "of what, and what is left out" is a step that a reader can be given.

## Inefficiency

- **`insn.py json_bench` without a filter ran 72 minutes and printed nothing.** One case
  parses 64 KB, 10,000 times under callgrind. I waited for its notice and did not look. A
  limit in the tool would have ended it after five minutes with the name of the case:
  `plan/tools.md`, H62. The habit that helps today is `--exact`, and a look at any command
  that has been silent for five minutes.
- **A reader's report that arrives cancels the calls still open.** I sent a dozen edits at
  once while readers ran, and some of them three times. Start the readers, wait for all of
  them, then edit.
- A stray `cat` that I had left in a command waited for input, and three minutes went by
  before the harness moved it to the background. The test name after it was wrong too:
  `x509_device`, where ctest has `x509_device_runs`.
- A footprint run on `hello_web` said +0 and proved nothing: that image does not link the
  code I had changed. `nm` first, as the worker's file says.

## Rework

- **A space lost at the end of an edit broke the configure step of every preset, twice.**
  The text to replace ended in "SOURCES " and the result read `random_benchSOURCES`. The
  second time was the same day. An edit's strings never end in a space: take the next word
  too.
- **The release step failed in three components for one sentence.** `random`,
  `random-linux` and `random-windows` had "Usage guide unchanged:" in the middle of a
  line. The check wants it at the start of one and does not say so. It could:
  `plan/tools.md`, G69.
- **I ran `ci.sh deps` too late, and the gate found a real fault.** The examples of `x509`
  and `x509-crypto` took `system_entropy.hpp` from `crypto`'s private `examples/`. The
  worker's file says to run it after the first commit that adds an include to a library.
  I read "library" as not meaning an example. `x509` has a copy of the nine lines now.
- `usage.py sync` inserted its standard sentences beside mine that said the same, three
  times: G70.
- A support page under `platforms/support/` was stale after a library changed. `ci.sh
  deps` said so, late.
- `readme_image.py measure` without `--check` rewrites the README. I took the change back.
- One mutant's `--from` text stood twice in `entropy.hpp`. `--check-spec` said so before
  the run.

## The work product

- `x509` and `x509-crypto` are two pages for one question that a program asks. The split
  is right for the dependencies (`x509` needs no cryptography), and each page has to send
  its reader to the other. A composed call, "is this chain good, for this name, now", in
  one place is the best thing 12m could do for them.
- `crypto_ct_test_O3` is new: the constant-time test ran on one optimisation level
  before, and the page would have claimed more than that. It still says nothing about
  AArch64, or about instructions whose time depends on their operands. The page says both.
- `x509::verify_chain` does not take a `const` verifier, which every program meets. It is
  in 12m.
- `web`'s `pulled_response` can be dropped without a warning. With one coroutine in the
  table such a call runs nothing and answers 200. That is the Linux lead's file.

## Scripts and tools

- I wrote three small scripts and used each one many times: one for the lines over 90,
  one that formats the examples, builds them and writes their outputs, one that checks a
  certificate made by OpenSSL. The second is `plan/tools.md`, G68, asked for a second time
  now.
- The OpenSSL probe found nothing wrong. The tests of `x509` and `x509-crypto` compare
  with libcrypto already, so before writing it I should have read what they cover.

## Instructions

- "Security code: no example shows a fixed key" and "every example's output is tested"
  pull against each other. What worked: the program takes its entropy from the real
  source, and prints only what does not depend on it. That belongs in the `usage-guide`
  skill.
- The skill's order, newcomer first and then the reader with the code, held up four times.
  Changing it saves nothing.

## Recommendations

- **skill** (`usage-guide`): a security example shows the refusal beside the success, and
  its entropy is real while its output does not depend on it.
- **skill** (`usage-guide`): ask the reader with the code what the recorded output should
  have been, before showing it.
- **agent** (`vtr-worker`): an edit's strings do not end in a space.
- **agent** (`vtr-worker`): look at a command that has printed nothing for five minutes.
- **script**: H62, G69 and G70 in `plan/tools.md`, and G68 once more.
- **code** (12m): one call that checks a chain, a name and a moment, with the
  cryptography in it.
