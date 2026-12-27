# Self-review: the website on a telephone and for a newcomer

- Date: 2026-12-27. Items: 12q (Contour's page, the reader's texts, the guides' titles, the
  tool for the curves) and 12o (three names, both themes on a telephone).
- Branch `worktree-agent-acd28c6185bdb4208`, final commit 54463f3ee, merged as 5058d2f80
  without a conflict. The lead numbered the tool request N140.
- The lead's note after the merge: `website_curves_test`, older than this batch, fails on
  the Linux lead's machine at a scale of 0.8.

## Process

- The walk over all pages (item 7) and the reader came last, as the brief has it. Both
  found things in pages that were already tested and committed: links 20 pixels high, a
  badge on a title. The walk with the audit page belongs at the start: it costs two
  minutes and gives the list from which the texts and the layout are done together.
- The reader's pictures were not looked at before the reader was started. One of them did
  not show what the question said (a `click=` with a wrong selector does nothing and says
  nothing), so the reader ran twice.
- What worked: two rough variants of the studio's preview, looked at in the two small
  windows, decided in one look what an argument would not have. At 360 x 640 the variant
  that sounded better showed only the names of the tabs.

## Inefficiency

- The studio's steady test ran five times for one badge (20 s each, in two kinds of
  letters): "Team plan" to "New", then three titles. The width that was left could have
  been measured once and the words chosen to fit.
- The site's whole check, the gate and the closing mutations were cheap (151 s, 13 min,
  7 entries), because only entries whose line or test changed ran. The selection by
  `--since origin/main` was priced at 110 min to 5.2 h and was not run.

## Rework

- Four mutants survived at their first run, and each showed a check that could not fail:
  - #174: `inSight` of the studio's page test takes an element that is not drawn (its box
    is all zeros) for one in sight. `steady_test.html` had the right form of the same
    helper; `page_test.html` has its own.
  - #309: a refused folder was tested by a part of the message and the status 2, which a
    browser's error gives too.
  - #300 and #302: a file's name that is too long was only tested for what it pushes
    down, and not for what it pushes aside.
- "Borrowed memory that finds its own way home" was my own title in the first pass, and
  the reader did not get it. I had kept the charm of the old one and called it done; five
  titles were written twice.
- The badge had lain on the title before this batch, in Windows' letters too at 320 and
  1081 pixels. The steady test looks for text cut off and text beyond the window, and only
  the dashboard's lines were compared with each other.

## The work product

- The finger's room is a pseudo-element around each link, in three style sheets with
  three numbers. One custom property for it would be better; not worth a change alone.
- "A finger hits it" (`elementFromPoint` 14 or 15 pixels over and under the middle) is
  written three times, in `first_test`, `hello_test` and `lists_test`. It belongs in
  `tools/browser/page.js` beside `pushes`. Another worker had that folder.
- `inSight` and `isSeen` belong there too, so that there is one form of each.

## Scripts and tools

- `build/slice.py` (a tall picture cut into columns beside each other) ran a dozen times.
  It is in N140, with `change` after `type=` and a `click=` that finds nothing.
- The audit page (`build/scratch/audit.html`: per page, width and letters, what is wider
  than the window, cut off, under 24 pixels high or under 12 pixels of type) was thrown
  away. As a mode of `check_site.py` it would have found the links before a person did.
- The reader took a fault of `look.py` for one of the page (Undo disabled after a change).
  A picture that a tool made by events is not what a hand makes.

## Instructions

- The brief: "a control too small for a finger" has no number. I took 24 pixels, that of
  WCAG 2.2, and 28 where a finger lands; a number in the brief would settle it.
- `.claude/agents/vtr-worker.md`, "Text for visitors": it asks for ten careless inputs for
  what answers typed text, and says nothing of titles and labels. For those a reader who
  sees only the list, before the commit, would have saved the second pass.

## Recommendations

- code: `tools/browser/page.js` gets `inSight`, `isSeen` and `reached` (a finger's room),
  and the page tests use them.
- script: `check_site.py audit`, the audit page above, for every page and both letters.
- agent: look at each picture before a reader gets it, and give the reader the list of
  titles before they are committed.
- prompt: a batch about a page's looks begins with the walk over all its pages.
- rule (tests): a check that an element is somewhere also asks whether it is drawn; an
  element that is not has a box of zeros, which lies inside of every window.
