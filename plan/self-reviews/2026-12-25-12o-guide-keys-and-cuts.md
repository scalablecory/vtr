# Self-review: the theme studio's third batch

## 1. Header

- Date: 2026-12-25. Plan item: 12o: the first field without a wait, a guide, the keyboard
  and what a screen reader gets, and wide themes whose status colors stay apart after a
  cut (decision 0239).
- Branch `worktree-agent-a7c9aeea9e7e4635e`, tip bb37065ae, merged by the lead as
  9bee0ee3c without a conflict. The lead first served an old page: `check.py build -p wasm
  theme_studio` leaves `site/` as it was. The README named the right target and did not
  say that the other one is not enough; it does now.

## 2. Process

- **The dearer search came first.** For the colors too near after a cut I made every
  search compare on every kind of screen, and then spent most of the time on making that
  cheaper: only the sights that refused, one of the others by turn, another order of the
  questions. Each moved the cost to another recipe. What worked was to leave the search as
  it was and look again only at a color that came out too near. The floor should have been
  worked out first: few palettes were short, so few needed any new work.
- **The mutation simplified the code.** The mutant that drops the comparison on a P3
  screen survived. I looked for a seed that needs it, found none in 80,000 codes, and
  removed the comparison. A survivor is first a question to the code, then to the test.
- **What a screen reader gets was read from the browser, not from the markup.** Reading
  the page's source had shown nothing wrong. Real keys and the accessibility tree showed
  five faults in one evening, three of them a focus that was nowhere after a button
  disabled itself.

## 3. Inefficiency

- About ten rounds of Clang over four to seven hard recipes, 1 to 3 minutes each, to see
  whether a variant fits a step limit. Clang does not print the steps that it used, so
  each answer was yes or no. The times of the parts at run time were the only ranking, and
  they are noisy below 10 %.
- The first closing gate was stopped after two minutes. It had found a missing CHANGELOG
  line, and the wasm test a recorded fingerprint that the change moves. Both are cheap to
  see before a merge: I had run the tests of `theme` and not those of `theme-studio`,
  which reads its output.

## 4. Rework

- **The recorded snippet** (`made=`): I changed what a library puts out and did not grep
  the applications for the old output, which the worker rules ask for.
- **The case "a color that a program gives stays"** was wrong twice. The library moves
  `danger` away from a given `info`, so nothing was near; it takes two given colors. I had
  written the case without reading what the rules do with one.
- **A mutant that was killed survived later.** It made the second look too dear for
  Clang's limit; after the look got cheaper it fitted. An entry about a cost has to be run
  again whenever the cost changes, not only when its line does.
- **Percentages in the decision record** were twice too high at first: I divided by the
  seeds, and the count was of palettes, two for each seed. I saw it when I counted again.
- **The documented 2 % was 6 to 18 %.** The sweep of the batch before had measured another
  thing than the check does. A figure in a Known hazard should come from a program that
  calls the library's own distance.

## 5. The work product

- Wide themes now have a part for each rule, so the compiler works out about 40 constant
  expressions where there were 12, and a plain wide theme takes a tenth longer to compile.
  Parts of two cheap rules could be joined again. Not worth it now.
- `core_parts` counts the second looks and `first_rule` finds them by walking the rules: a
  part without a rule is a second look. It is short, and has to be explained. A table of
  steps would say it by itself; worth doing when a third kind of part comes.
- `keys_test.txt` lists every control by name, so any new control changes it. That is
  meant: the change is then read by somebody. It is 130 lines.

## 6. Scripts and tools

- **Steps of a constant expression**: a script that takes a source and finds by halving
  the least `-fconstexpr-steps` with which it compiles, for each constant. Input: a file
  and its flags; output: a line for each of the dearest. It would have replaced the ten
  rounds and the ranking by time.
- `tools/browser/tree.js` came out of this batch. The web app's pages could be tested with
  it the same way.
- `mutate.py` showed nothing for six minutes while other workers' builds ran; its log did
  not exist yet, because an earlier command of the same line still built. One job for each
  command, as the rules say, would have told me which.

## 7. Instructions

- `vtr-worker.md`, "Limits that always hold", says to run mutations "whose code or killing
  test changed in behaviour". An entry whose oracle is a limit on cost changes its verdict
  when other code gets cheaper. It does not say that.
- The harness asked for a final report during a pause, and I sent one that nobody needed.
  The lead's answer, "paused" and two lines, could stand beside the `PAUSE` rule.

## 8. Recommendations

- **Script:** the least steps for each constant expression of a file (section 6).
- **Agent:** a promise with a budget is first kept for the cases that break it, by a
  second look, before the search for all cases is made dearer.
- **Agent:** entries whose oracle is a limit on cost (steps, bytes, frames) are run again
  when that cost changes.
- **Agent:** for a `PAUSE`, "paused" and two lines are enough, also when the harness asks
  for a report.
- **Rule (tests):** a surviving mutant may mean that the code is not needed: look for an
  input that needs it before a test is written for it.
- **Code:** `theme_studio` could build the site too, or the site's target could have the
  plain name, so that the obvious command gives the page.
