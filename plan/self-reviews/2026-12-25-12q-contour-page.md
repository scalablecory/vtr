# Self-review: Contour on a visitor's own file, a page of the website

## 1. Header

2026-12-25. Phase 12q, part 3, "Contour on a file". Branch `website-contour`, handed over
before its merge at the lead's request, so there are no merge notes yet. The lead's
messages changed the task ten times after the first brief: a chart, a player with a
switch, "more than a boost", two pictures, a third choice for the ear, then "finish it
now".

## 2. Process

- The page was built as a file converter first, and its reason to exist (what makes
  Contour more than a boost) came last, from the owner. The numbers that answer it (where
  the peak is at each setting, the same for an ordinary boost) take one small program.
  Printed on the first day they would have been the page's headline from the start.
- The sketches with real numbers, one page without polish, settled the pictures in one
  round. They should have come before the first chart, which showed "just a simple
  frequency boost", in the owner's words.
- One fresh reader took 22 seconds and found a false sentence that I had passed over in
  every reading: "the voices stay as they are", beside a picture in which 120 to 250 Hz
  rise. The brief for workers puts the reader after the owner's last remark; for a page of
  text a reader costs so little that one before each showing pays.

## 3. Inefficiency

- `website_contour_test` takes 18 to 20 seconds, since it waits for real sound. Each
  change of a sentence ran it again, though only the expected text changed.
- The first command of a wasm test in a session configures the preset; a new `.html` in a
  `foreach` of the CMake file needs that too, by hand.
- Printing whole files to find one line filled the context: a `grep -l` over
  `examples/theme-studio` listed its fuzz corpus.

## 4. Rework

- The text was written three times. Each version answered the last remark ("and what it is
  not", "no fixed filter can do that") and not a visitor. The rule about this is now in
  the worker's file; it came from pages like this one.
- "Top" stood for the peak of the bass and for the highest notes, in one paragraph.
- The looks had no test until the end. The first run found words on each other at 320
  pixels, a number cut off with wide letters, a player wider than a telephone, and a
  volume read as "1". Three of the four were there from the first version, and the owner
  was shown it.
- A mutant that survived (one column for the player on a small telephone) showed that the
  rule was not needed: a line that may break was enough. The rule went.

## 5. The work product

- `examples/website/page/contour.js` holds the player, the workers, the knobs and the page
  in 370 lines. The player (`connect`, `slower`, `begin`, `silence`) could be a module of
  its own, as the charts are. Not worth doing now.
- The check for words cut off or on each other is in `contour_looks_test.html` alone. It
  suits every picture of the site and belongs in `contrast.js`'s neighbourhood, for the
  page tests of the others.
- The two bass knobs need a sentence to say that they are one. A single knob under the
  picture would not.

## 6. Scripts and tools

- `look.sh`, a scratch script (build the site, copy it, put a made-up song in, take
  pictures at given sizes) ran after nearly every change of the page. As a mode of
  `tools/browser/look.py` ("with this script in the page") it would serve the other pages.
- `check.py test website -p wasm` refuses, since no test has that name; the eight names of
  the site's tests were typed each time. A substring that is asked for as such would do.

## 7. Instructions

- `.claude/agents/vtr-worker.md` says "the page's own mutations and a fresh reader come
  after their last remark". Nobody knows which remark is the last; the owner's question
  "the contour page still isn't in this" shows that waiting for it held the page up.
- The same file puts the self-review after the merge, and the lead asked for it on the
  branch before. Both work; the second has no outcome of the merge in it.

## 8. Recommendations

- agent: a fresh reader before each showing of a page, not only after the last remark.
- agent: what waits for the owner's remarks is merged meanwhile, marked as a draft.
- rule (tests): a page's looks test (contrast, cut off, on each other, widths) comes with
  the page's first version.
- script: `look.py` takes a script to put into the page.
- script: `check.py test` with a pattern that names several tests.
- code: the check for words cut off or on each other for all pages of the site.
