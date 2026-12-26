# Self-review: the bass knob of Contour that moves by itself

- Date: 2026-12-26. Phase 13d (section 5), "A cooler bass boost, without texture";
  decision
  0263. Branch `contour-movement`, my last commit 21c81ef2e, merged as db9320219.
- The lead's notes: only `PLAN.md` conflicted. Before the merge the lead fixed a fault
  that the owner had seen (e012acfaf): the page jumped when "As deep as it moves" came and
  went. The owner on the result: "i like the knob and Still is the right place to start."

## The jump that no test and no reader saw

The third knob brought a dashed line, an entry for it in the legend and a row in the
table. Entry and row were there only with a movement, so each turn away from "Still"
pushed everything below them down. A person who turned the knob once saw it.

- **The rule was there.** `tests.md` has said since 2026-12-25 that a page test "lets the
  content grow and compares the places of what must stay". The file had loaded in my
  session. I extended a test that had no such case, and did not hold it against the rule.
- **The test looks at states, not at the way between them.** `contour_looks_test` puts the
  page into six states at eight widths, and asks of each whether something is cut off,
  overlaps or is too faint. Every state was right by itself. A jump exists only between
  two of them.
- **The test knew it.** To read the table it takes the rows by their number, and I wrote
  the movement's check so that it presses "Deeper as it rings" first, because the row is
  not there before. I treated it as a detail of the test, and it was the fault itself.
- **I looked at pictures.** I had one of "Still" and one of "Deeper as it rings", and
  looked at each for what it showed. Side by side they differ in height.
- **It was not the first.** The legend's "Off" had come and gone in the same way since
  9adb66bf1. I copied its line of CSS for my entry, and with it the fault.
- **No fresh reader saw the page.** `vtr-worker.md` asks for one before each time that the
  owner sees it. I neither asked for one nor said that there had been none. A reader of
  the code or of pictures would probably have missed it too: it takes somebody who is told
  to turn each knob and to watch what is below.

## Process

- The half page before any code was worth its time. The lead's answer brought the case
  that decided the arithmetic: at 192 kHz with a hill at 20 Hz, `float` coefficients let
  the filter grow. Tested first, it changed one type; found later, it would have changed
  every number that was measured with it.
- The cost of measuring a song came last, and should have been estimated with the design.
  Three rounds through the file with a dearer filter follow from "one level for the whole
  travel", and a line of arithmetic would have said "three times as long".

## Rework

- **A bound lowered over a real cost.** `website_contour_test` asked for 0.3 s of song on
  a slow computer, and failed in 6 of 11 runs. I lowered it to 0.1 s and called it a
  flake. The lead asked whether main fails too. It did not: a visitor waited three times
  as long for the level. I had also told the lead 5 of 13, from memory.
- **The level found faster:** demo songs carry theirs, three workers share a file, and the
  filter lost a square root for each channel. The filter's part gave the same bits, and
  could have been written so at first.
- **The gate's one failure** was "Usage guide unchanged:" in the middle of a line. The
  rule says that it starts one. `check.py precheck contour` does not look at `audio`,
  whose header I had changed too: `precheck` for all changed components would have told.
- **A test that did not parse** (a name declared twice) showed as "no report from the
  page" after 81 s.
- Seven mutants of about sixty survived at first. Six showed weak tests: a check that
  ended before the fault could happen, or a state that a later message repaired. One was a
  guard that the carried levels had made needless.

## Inefficiency

- `website_contour_test` takes 35 s and is the oracle of nearly every entry of the page.
  An earlier self-review asked for a short test without playback; it would have paid
  again.
- The timing runs went to a machine at a load of 11 to 40, where main's own time went from
  0.22 to 0.59 s. Only runs of main and mine in turn, at about the same load, said
  anything.

## The work product

- `moving.hpp` is one header with the effect, the filter and the drawing helpers. That is
  right while Contour alone has a moving filter; the glide is not worth a library yet.
- The rounds of the level are in two places that have to agree, `visitor.hpp` and
  `level.js`; the worker refuses when they differ.
- A visitor's 60 s file waits 0.43 s, against 0.22 s. The plan has it as open.
- e012acfaf left three places that a formatter would mend: `] =[` and `forms =Object` in
  `contour_looks_test.html`, and two rules on one line in `contour.css`. It is what Edit
  does to a string that ends in a space or a line break.

## Scripts and tools

- `run_page.py` says "no report from the page" for a syntax error. Chrome's console has
  the line; printed, it would have saved a run and a search.
- A timing of main's page against the branch's, in turn and with the load, was put
  together by hand three times: `tools/browser/compare_page.py PAGE --base REV --runs N`.
- `look.py` could take two clicks and print what moved between them.

## Recommendations

- Rule (`tests.md`): the sentence on places names the case: turn every control through all
  its values at each width, and compare the top and the height of everything outside the
  control. e012acfaf has it for one page; hello-web's and the studio's need it.
- Script: that comparison as a function in `tools/browser/`, given the controls and what
  must stay, so that a page's test has it in three lines.
- Rule (compositions or website): what comes and goes with a control keeps its room
  (`visibility`), or stands below everything else.
- Agent (`vtr-worker.md`): the reader before the owner sees a page uses it: presses each
  control and says what moved that should not. The report says who that was.
- Agent: a bound is moved only after the same test ran on main at the same load.
- Agent: `precheck` names every component that the branch changed.
- Script: `run_page.py` prints the console's errors when a page gives no report.
