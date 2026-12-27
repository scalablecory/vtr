# Self-review: the website in a runner's letters, and the first page's sample

- **Date:** 2026-12-26. **Task:** what a GitHub runner's fonts break on the website fails
  here first; then steadiness of the pages, and hello-web's part of the first page.
- **Plan item:** phase 12q, "Publishing" and "The owner's remarks on it".
- **Branch:** `worktree-agent-a7c569b6d57eeb9f8`, final commit 86113aecc, merged as
  4401cb0ab without a conflict. No fix by the lead is known to me.

## What the next worker on the website needs to know

- `examples/website/check_site.py -j 3` is the check before a publication: 154 s, all
  pages, each in this system's letters and in a runner's. A new page test goes into its
  `STEPS`, or `website_check_test` refuses it.
- Take a picture in a runner's letters early:
  `tools/browser/look.py --site build/wasm/vtr/website/site --out DIR "NAME /vtr/ 1280x1150 runner"`.
  Code that fits at 1280 in Windows' letters wrapped in DejaVu Sans Mono.
- Nobody has read a font's name on a runner. The mapping in `tools/browser/letters.js` is
  from public lists, and one known failure agrees with it. The steps `contour`,
  `settings` and `sound` stay in `UNTRIED` until each has passed there.
- Anything that comes and goes on a page needs its room reserved. `pushes` in
  `tools/browser/page.js` finds what does not have it.
- The first page's sample is `examples/website/sample.py`. A change to those lines of
  `hello.cpp` stops the making of the site, on purpose.
- No page may say or suggest that vtr has run on a physical computer.

## Process

- I should have looked at every page in the new letters right after the mechanism worked.
  I wrote tests first, and the pictures then changed the layout under them.
- The control-by-control test of the studio was built, and then the studio went to another
  worker. That work lies on a side branch, its mutations never run.
- A reader who sees only pictures was worth more than one more test: 15 findings, among
  them two controls that pushed the page and that no test had. It came after the
  mutations; it belongs before them.
- For the sample, a reader's ten seconds (9 s of an agent's time each) changed the order,
  the button's words and the number of marks. A picture is enough for that; no test is
  needed first.

## Inefficiency

- Mutation runs of page tests: an entry costs a whole page test, 3 to 40 s and twice that
  with the baseline. I ran them in seven batches, and nothing can be built or committed
  meanwhile. The last one ran 62 entries, though I had started it for the two that the
  gate named: `--only branch --skip-proven` selects more than the gate's note says.
- `website_first_test` takes 17 s for a change of one word in its expected text.
- I ran 6, once 12 and once up to 8 browsers at a time against a limit of 3, because
  `check.py test` without `-j` takes its own number.

## Rework

- Two mutation entries that Verdana's letters killed survive in a runner's. I replaced
  `?wide` before I had run its entries with the new letters, so I learned at the end that
  the new letters reach less in two places. Run a replaced oracle's entries first.
- Pieces of a test and of a mutation entry quoted code that I had just moved
  (`excerpt()`, a grid's columns that then stood twice).
- `<wbr>` inside a button's name is read out as a space; the keyboard test found it.
- The boards' page called a virtual machine "the real thing". It had said so since it was
  made, and I had looked at that page's pictures. It took the owner's remark on another
  sentence to look for it.

## The briefs

- The sample changed three times while I was closing. The first message asked for a
  program of the site's own, built and booted, with a driver's include. I had read the
  hosts' README, `vtr-app.cmake`, the PCI library and the display's sources for it when
  the owner said that the recording must not change. One question to the owner before the
  brief ("another program, or the one in the recording, shortened?") would have saved it.
- The rule "no line that the image does not have" and "in order" gave a first look full of
  marks, which the next message called broken. It was my reading that was too exact: the
  owner had asked for something that "leaves out a lot".
- The low-level include was the owner's idea and went when they saw it. The early look
  before any test is what kept that cheap: about ten lines were thrown away. Keep it.
- "On hardware" came in as the owner's words with "maybe", and I built it as it stood. The
  boards' page and the README say the opposite. I should have sent that back at once, and
  not kept it for the report.
- Closing the batch and then taking one more item delays all that was finished. The fonts
  could have been merged at b22f7e32d, with the sample as an item of its own.

## The work product

- `contour_looks_test.html` still compares places by code of its own beside `pushes`
  (N111). Worth doing with the next change to that page.
- `CUT` in `sample.py` leaves things out without a mark. That is what the owner wanted
  here; it should not spread to other excerpts, which promise the program's own text.
- The layout tests know what is wrong (too wide, on each other, cut off), and not what
  looks poor: a last word alone in a line at 1280 in a runner's letters is still there.

## Scripts and tools

- I made contact sheets of several pictures by hand four times. `look.py --sheet OUT` with
  a scale and a crop would give one picture to read in place of six.
- `check.py gate`'s note on entries without a verdict could name the command for exactly
  those (`--only 80`), not for the whole branch.

## Instructions

- `vtr-worker.md`: "Work that the owner looks at while it is built: first the tests of
  what will not change" is right, and the lead's "no tests or gate until the owner has
  answered" was clearer. The harness then demanded a report while I waited, and the
  interim one cost a page. The file's "`paused` and what is left in two lines" could cover
  waiting for the owner too.

## Recommendations

- **prompt:** ask the owner which program a sample is about before briefing it.
- **prompt:** merge a finished batch before adding an item of another kind.
- **agent:** a claim in text for visitors is compared with what the tree says (the boards'
  pages, the README), also when the words are the owner's; a conflict goes to the lead at
  once.
- **agent:** a fresh reader of pictures comes before the mutations of a page.
- **rule** (`tests.md`): when an oracle is replaced, its entries run on the new one before
  the old one goes.
- **script:** `look.py --sheet`; the gate's note with the exact entries.
