# Self-review: phase 12q, part 1, the website

## Header

2026-12-25. Phase 12q, part 1 (`plan/phase-12q-website.md`), and one request of the
owner's for the theme studio (`plan/phase-12o-theme-studio.md`). Merged as `e36bd73ce`
without conflicts. The lead's changes: the claim names `examples/website/`, and a note
tells the other lead of `lines.toml`. The workflow has not run yet, so its faults are not
in here.

## Process

- **Showing a rough page first was right.** It was committed at 11:01, before the build,
  the tests and the record. The owner's remarks then changed the header, the disclaimer,
  the height of the recording and the place of a figure, and no design work was lost but
  that.
- **The tests came too early for the same reason.** `0e19fdc4b` had page tests, expected
  text and mutations fifteen minutes later, and three rounds of remarks followed. Each
  round recorded the expected text again and reran entries. I would have written the build
  script and its tests, and held the page's own mutations until the owner had answered
  once.
- **The fresh readers read a page that then changed.** Both came before the owner's
  remarks. No fresh eye saw the final disclaimer, the WebAssembly text or the figure in
  the text.
- **I looked with an instrument that hid the fault.** Until the owner told of the scroll
  bar, neither my pictures nor any page test had a scroll bar, and I had not asked what
  the headless browser leaves out.

## Inefficiency

- The closing checks ran more often than main's changes asked for: `ci.sh deps` (88 to
  118 s) after each merge, two of which brought documents or tools alone.
- `website_page_test` takes 20 s, most of it for 108 window sizes, and ran at every change
  of a word. A page test with a filter, as `check.py test NAME "case"` has for C++, would
  have taken a second or two.
- Three background jobs each held the tree while a small request of the owner's waited.

## Rework

- **A name declared twice in `site.js` stopped the page, and old pictures hid it:** the
  picture script failed to write and I looked at the last run's files. It deletes them
  first now. Cause: my scratch script reported a path whether or not it had made the
  picture.
- **The first fresh reader was started before its files existed**, and its files had names
  that said what the page was. A second one was needed.
- **The screen was cut in low windows** when one of the last lines was chosen. I had
  tested two window sizes; the test now goes over a grid of them.
- **The studio's bar:** one line for the request, then three more jumps that only the real
  bar showed: 10 px under the row of colors, "Copy" on a second line beside "Does not
  compile yet", "Paste" moved by "Copied". The first two were there for every person who
  used the studio; the phase's tests said "the field moved by: 0" all along. Cause:
  `--hide-scrollbars` in every run of `tools/browser/browser.py`.
- The room for the bar pushed the snippet 2.6 px below a 650 px window; an old test caught
  it.
- An Edit whose text ended in a space lost it, and a mutation run was refused on its
  baseline. The worker file warns of exactly this; I read it and did it.

## The work product

- `make_site.py` stayed a script for one page and refuses a value that the tree no longer
  has. That was the right size. `lines.toml` is the weak part: it ties lines of
  `hello.cpp` to words on the recorded screen by hand, so whoever changes either must
  change it, too. A test tells them, and the lead's note does; part 2 should not add a
  second file of that kind.
- `site.js` does four things (the lines, the recording, the loading of the module, the
  strips). With part 2's pages it should be split by page, not grow.
- The theme is made by the library and committed as `colors.css`, which a test compares.
  Good, but the test is native and the page tests are wasm: no one preset runs all of the
  site's.
- No tier runs the wasm preset. The site is the first thing here that the public sees, and
  a change to `theme` or to hello-web can break it with every tier green. The workflow's
  own tests catch it only on the day somebody publishes. Worth closing before part 2.
- A chosen chip in the studio is bold and a few pixels wider, which moves the chips after
  it. Small; still open, and only in my report until now.

## Scripts and tools

- **`tools/browser/look.py`, proposed.** I built the same thing under `build/` as two
  scripts and ran it more than twenty times: build a site's target, serve it, take
  pictures by name, address, size and light or dark. Input: a folder and lines of
  `NAME PATH WxH light|dark [bars]`; output: the paths, or which picture was not made. It
  needs a frame page, since a browser's window is never narrower than about 500 px, and
  that costs the next one an hour as well.
- **`run_page.py --write-expected`**, to put what a page reports into its expected text
  after showing the difference. I had a scratch script for it (`record.sh`), and where I
  typed the lines by hand instead, I got one wrong.
- **`mutate.py` calls every wasm mutant "unchecked"** in its compile step, also one of a
  style sheet, where there is nothing to compile. It is right, but reads like a warning.

## Instructions

- "Never two builds of one preset at the same time" and "while a build or gate runs, edit
  only Markdown" left a request of the owner's waiting for a run whose result it would
  make void. The rule could say: a request that changes the files under test ends the run.
- `.claude/rules/tests.md` says nothing on page tests: what the headless browser leaves
  out (scroll bars, until now), and that a layout is tested by a grid of windows and by
  content that grows.
- The brief's "Before the report, let a fresh reader..." has no word on remarks that come
  after. For a page that the owner is looking at, the reader belongs after the last round.

## Recommendations

1. **script:** `tools/browser/look.py`, as above, before part 2 begins.
2. **script:** `--write-expected` for `run_page.py`.
3. **rule** (`tests.md`): a page test runs with what a person's browser has; one case lets
   the content grow and compares the places of what must stay.
4. **code:** a tier, or at least the gate of `theme` and hello-web, runs the site's page
   tests.
5. **prompt:** for work shown to the owner while it is built: tests of the parts that will
   not change first, the page's mutations and the fresh reader after the owner's last
   remark.
6. **code:** the width of the studio's chosen chip.
