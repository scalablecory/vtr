# Self-review: the theme studio's rough spots, and a dashboard

- **Date:** 2026-12-26. **Plan item:** phase 12o, eight items on the studio's page and
  `libraries/media/theme`.
- **Branch:** `worktree-agent-a9e83a858f18d6ea4`, a6397ca6e, merged as d42e4ddc5.
- **The lead's notes:** a conflict in `PLAN.md`'s generated section only, no fixes. After
  the merge `check_site.py` in full (121 s) and the outer tier (362 s) passed.

## Process

- Item 3 asked for a repair of something that no longer happened: the library already
  lent a gray its hues. Running `derive` on `#808080` first showed it, and the item
  became two sentences on the page. A brief's fault is reproduced before it is designed
  for.
- Measuring item 6 changed it from "close with the numbers" to a repair: the way over the
  gap cost 7 % with GCC and about 10 % with Clang, and gaps exist only between hues 241
  and 265.
- The readers who saw only pictures were worth their cost. "Reset" was my favorite, and a
  reader feared that it resets everything; "Reset color" came from that.
- The sketch of the dashboard before its code brought the lead's condition on contrast
  early. Built first, the lanes' names in chart colors would have been written twice.
- The page's mutations ran before the full `check_site.py`. The other order was better:
  the site's check found a fault in the layout, and the repair came after the mutants
  had run on the old one.

## Inefficiency

- The gate took 21 min 46 s, over the limit of 20, on 4 processors. Its estimate said
  11 min 33 s, up to 18 min 22 s. Where it went: precheck, tidy and deps 5 min 49 s,
  theme 7 min 15 s, the studio 5 min 28 s, the website 2 min 17 s, three images' probes
  57 s.
- **What would have split well:** theme alone, right after its commit f008f3903. Nothing
  in the library changed after it, and the page's work went on for hours. That gate is
  theme's 7 min 15 s with its probes, tidy and deps, about 13 minutes at most, beside
  work on the page's text. The closing gate of the studio and the website is then about
  13 minutes too. The brief said "the gate once, at the end", and the worker file says to
  split only with more than four components. The number of components is the wrong
  measure: a library with 36 tests that compile something weighs more than two pages.
- 36 of theme's 59 tests only compile something or check that it does not compile: 10 min
  43 s of processor time with Clang, 4 min 35 s with GCC. On 4 processors they are most
  of theme's test time.
- linux-asan, both 32-bit presets and the three images were configured for the first time
  inside the gate, though the worker file says to build the gate's presets before it.
- `ci.sh deps` ran by itself (153 s) and again in the gate (141 s).
- windows-clang was not in the gate; its note at the end sent me to a run of its own,
  2 minutes, most of it a first build. It could have run at the library's commit.

## Rework

- Three mutants of the page survived. Two showed weak tests (views in two rows; arrow keys
  to lines that are hidden). The third showed a CSS rule that did nothing, since the
  script already made up for the movement; I removed the rule. Trying each rule without
  itself when it was written would have shown it.
- The dashboard's times and one name were cut off in the runner's wider letters. I had
  looked at it only in Windows' letters. The brief said that every layout needs room for
  letters a fifth wider, so the first picture should have been taken in both.
- An older mutation entry (arrow keys at the third color's part) went stale through my
  edit, and once rewritten it survived: its test had not covered the case.
- In my report I called the lead's word "Page" replaced by "Article" one difference; it is
  also the only place where I left a condition's wording without asking first.

## The work product

- `has_no_gap` holds two hues as numbers, 236 and 270, found by search with some room at
  each side. They hold for sRGB, P3 and Rec. 2020. A further gamut needs the search again,
  and only the tests in `theme_pieces_test` say so.
- `page/preview.js` now draws two pictures of its own, the chart and the dashboard. A
  fifth thing should bring a file for each.
- On a telephone the preview is below the first screen while a color is dragged. That is
  the biggest fault left on the page, and is filed in 12o. It deserves a sketch before
  another preview is added.
- `theme_bench`'s table in the README is older than the way over the gap. It wants a quiet
  window.

## Scripts and tools

- Pictures in both letters: `look.py` with an option that takes each picture twice, in
  Windows' letters and in the runner's. It would have saved the late repair.
- `check.py gate` has no `-j`. I limited it with `VTR_TIDY_JOBS=4` and `taskset`, which
  its estimate does not know, so the estimate was too low by half.
- The gate could say in its first lines which component weighs most and that it can go
  first, when its upper estimate is near the limit. Here it was 18 min 22 s.

## Instructions

- `vtr-worker.md`: "With more than four, gate each group as it is finished". See above:
  the estimate should decide, not the count.
- `vtr-worker.md`: "fuzzing; then the mutations; the gate last" does not name a page's
  whole check (`check_site.py`). It finds a fault in 2 minutes, so it goes before the
  mutations.

## Recommendations

- **Agent:** split the closing gate when its upper estimate passes 15 minutes, a library
  that is finished first; for a page, `check_site.py` before its mutations.
- **Script:** `look.py` in both letters; the gate's estimate takes the processors it may
  use into account.
- **Code:** look at whether theme's 36 tests that compile something need every compiler
  each time.
- **Prompt:** a fault that a brief cites is marked with when it was last seen.
