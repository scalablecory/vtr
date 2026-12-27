# Self-review: Contour's smooth curves, and the loud level on its page

- **Date:** 2026-12-26. **Plan items:** phase 12q, "The curves in Contour's pictures are
  smooth" and "Contour's page can play at a loud level".
- **Branch:** `worktree-agent-a23dab63a6ed572ab`. The curves: d27ed81f5, merged as
  c832397be. The loud level is written up here before its merge, as the lead asked.
- **The lead's notes on the curves:** no conflicts and no fixes; the outer tier (226 s)
  and four page tests passed after the merge.

## Process

- For the curves, measuring first settled the question: the owner asked about linear
  light, and the pictures showed two faults, 5 grays at an edge and a middle that wanders
  by 0.28 of a pixel. Light alone would have mended the smaller one.
- The curves were committed for the first time when they were finished. A page of drafts
  and a served copy stood in the scratch folder meanwhile, and each change was made in
  both.
- For the loud level, 60 s of both demo songs went through a native draft before the page
  was touched. That chose one `headroom` for all three voices, the limiter on what is
  heard alone, and 40 dB a second for the way up. None of it was built twice.
- The fault of this piece was found by the page's test and by none of the native ones: a
  boost that began to run in the middle of a song took 1.3 dB from the level for good. The
  native draft had chosen the level in silence, as nobody does.

## Inefficiency

- `website_contour_test` went from 38 to 61 s with the level's part in it. The part was
  written there, run three times, and then moved into `website_level_test`. The time of
  the parts could be added up before: 23 s of listening.
- The hook refused several commands that wrote only to the scratch folder: a redirect
  to `$D/x`, `sed -i` on a scratch file by a variable, Python that writes a JSON file
  there with a repository path elsewhere in the command.
- The page tests' 20 older mutants of the curves took 9 minutes, since each one is a whole
  run of a page.

## Rework

- Curves: six mutants survived at first. Five led to checks; one only made the code
  slower. The edge at the window's top and bottom was 0.037 of a pixel off at a slope of
  6, which a test against counted places found.
- Loud level: a test that the boost has its room before it is heard passed with that line
  taken out. The start of a tone needs more room than the tone, and hid what it was to
  show; the sound now comes slowly. A sweep over 1,900 sounds in a scratch program found
  one for which the boost needs more room, after two guesses had not.
- An older mutant of `live.hpp` (what an old treble still needs) survived. It had since
  01baee938, where the movement gave the file's room some decibels to spare; the same
  mutant fails at the commit before and lives at that one. The test now takes the room
  from the player.
- A test wanted the same number after a jump in the song. The jump is a peak itself, of a
  height that depends on when it comes, so it is held to a range now.

- After the merge, the test of looks failed on another machine: a scroll bar under the
  table of numbers came with a longer number, at a few widths of the window that depend on
  the letters. The test has ten widths, and none of them met it here. A scan of every
  width found it in two minutes. The test now holds what does not depend on the width: how
  wide the table is.
- `website_curves_test_runner` failed once in a gate, and I reported it as "passed in
  every later run". Its message named no file, so nothing could be learned from it
  afterwards; the wait now says what did not arrive.
- The loss at the edge of a jump was given as 1.8 dB from steady tones. The two songs were
  at hand then, and would have shown at once that it is rare in music.

## The work product

- `live.hpp` has 470 lines and does two jobs, `curve` and `live`. The next addition should
  begin by taking `curve` into a header of its own.
- `live::process` mixes the voices in one loop for the steady level and again in `sink`
  for the loud one. One path would be shorter, but the steady level's samples were to stay
  the same to the bit. Not worth doing now.
- `listening.js` has what two page tests need to hear a page. `contour_test.html` is still
  the longest page test, and could be cut where the slow computer begins.

## Scripts and tools

- A program that plays a file through `live.hpp` and prints the level at chosen seconds
  was written in the scratch folder and rebuilt by hand for each draft. As an example
  program of `contour-wav` it would let anybody check another demo song.
- `check.py test` prints the last lines of a page test's difference; for the whole I read
  the log each time. A `--write` that takes the page's text as the expected file, once it
  has been read, would save copying lines by hand.

## Instructions

- "Never filter a check's output to its last lines" and output kept out of the context
  pull against each other for page tests, whose difference is the output.
- The brief for the loud level gave the questions (a jump, a pause, the saved file) and
  left the answers open, with "choose, measure, write why". That worked well.

## Recommendations

- **rule (tests.md):** a test of what a sound needs lets the sound come slowly, or says
  that its beginning is what counts.
- **rule (tests.md):** what a visitor can choose while something plays is tested chosen in
  the middle of it, not only before it begins.
- **rule (tests.md):** a test that nothing moves also compares the width of what can
  scroll: whether a scroll bar comes depends on the letters and the window.
- **script:** `no_shell_edits.py` could follow a variable that is set to a literal path
  outside the repository in the same command.
- **script:** `check.py test --write` for a page test's expected text.
- **code:** `curve` out of `live.hpp` before the next addition there.
