# Self-review: phase 13h wave 3, `check_deps.py` and the `deps` stage

## Header

- Date: 2026-12-13.
- Task: 13h wave 3, the `check_deps.py` and `deps` item: B1 (component rows), B6
  (anchors, later widened to paths in code spans), B7 (no ticked item over a gap), B8 (no
  includes into another component's private directories, ratcheted), B10 (generated
  review, compliance and decision indexes), B17 (remedies). The lead added three things
  during the work: `tools/mutate.py --cmd`, the 13h tool gap about a stale linux-gcc
  manifest, and running every `tools/tests/test_*.py` in `deps`.
- Branch: `worktree-agent-a543952a46092006a`. Final commit fc0f48cb, merged as 0175166c.
  `mutate --cmd` (ae9e027f) was fast-forwarded to main early.
- Lead's merge notes: no conflicts. The generated review index replacing the hand counts
  was accepted. The item took 315 tool calls and 26 minutes. Every merge that touches
  CMake now costs a 75 s reconfigure in `deps`.

## Process

- **Order of the work.** It went: `mutate --cmd` (on request), then B7, B6 and B1 in one
  new file, then B8, then B10. Mid-way came the B6 widening and the test discovery.
  Building the checks before the indexes was right. The checks were small, and B10 then
  reused B7's item parser (`docs_check.item_spans`, `own_text`, `groups`).
- **What I should have read first.** I read the 13h item, chapter 12's table, and the
  AW-1, AW-24, AW-37 and AW-40 sections. I should also have read the A7 self-review and
  13h's A7 tick before writing any of B7. The brief said "a ticked item with unticked
  sub-items fails", and A7's convention says the opposite. I found that only by scanning
  the tree, then asked, and the lead corrected the brief. It cost one message and no
  rework, but reading A7 first would have caught it before any code.
- **What would have split the item better (the lead asked).** It held three kinds of
  work with nothing in common but the `deps` stage:
  1. Mechanical checks with a ratchet (B1, B6, B7, B8, B17). About 25% of the calls; one
     worker could do these in under 10 minutes.
  2. The review-index generator (B10's hard part): designing the id grammar and the
     open/fixed rules, then 42 report edits. About 45% of the calls, of which 84 were
     the per-report Read and Edit pairs alone.
  3. Tool plumbing: `mutate --cmd`, manifest staleness, test discovery, the decisions
     and compliance index generators. About 20%.

  The cut that would have paid is (2) on its own, with the brief saying that each report
  gets an `Index:` line. The 84 calls were forced by the worktree rule "Read before Edit"
  plus the hook refusing a script that writes files. A small `tools/indexes.py declare`
  mode, writing the line from a table, would have made them one command. I didn't write
  it because it would have been used once. In hindsight it was cheaper than 84 calls.
- **When I tested.** Each check was run against the tree before its unit test was
  written. That found real data first (the 13f `partial:`, 29 broken-path classes), and
  was right. Mutation specs came last, in one pass, and caught one weak test (the group
  bullet).

## Inefficiency

- **The 84 Read and Edit calls for the report `Index:` lines.** About 8 minutes. See
  above.
- **The configure.** The worktree had no `build/linux-gcc`, so the first configure took
  93 s, run in the background. Testing the staleness path cost another 80 s. Neither
  blocked me.
- **The review-index design took four passes**, each a comparison against the
  hand-written column:
  - plain bullets that group checkboxes;
  - "(P11Q-2, P11Q-32 fixed)" inside an unticked item;
  - the merged ad-hoc branch's stale unticked list (coro-alloc);
  - a prefixed range followed by a word ("R-1 to R-5 of").

  Each was found by `proto.py`, a scratch script that printed generated and hand counts
  side by side. That was the right tool. Writing it before the first draft of the
  generator would have exposed all four at once.
- **The hook blocked an inline `python3 -c` writing to the scratchpad.** It matched
  "inline Python writing a repository file" although the target was under `/tmp`.
  Moving the code into a scratch `.py` file cost one retry.

## Rework

- **The broken staleness test in `ci.sh deps`.** The first version used `xargs find ...
  -newer`, and xargs appended the paths after `-print`. I caught it with a touched
  CMakeLists before the commit; no damage. Cause: I wrote shell from memory without
  running it at once.
- **B7's own-text rule was changed twice.**
  - The first version stopped an item's text at its first deeper list item, which missed
    13f's paragraph after a bullet list.
  - The second included every plain bullet. That made "P12S-30 to 36" (a group header)
    the unticked parent's text in the index.
  - The final rule: checkbox sub-items, and plain bullets that group checkboxes, are not
    the parent's text.

  Cause: there was no specification of the plan's list shapes. The A7 file and two real
  phase files were the specification, and I read them late.
- **After merging main**, 14 new `docs_check` failures came from the C2 rule files. Rules
  write component-relative paths such as `tests/mutations.json` generically. The fix was
  to accept a `tests/`, `examples/` or `benchmarks/` path that exists in some component,
  and to add `--prune`. The same merge surfaced git listing a conflicted file three times
  (ticks reported three times), and a stale `partial:` in D17. Cause: main's documents
  changed under a check that had no notion of "a component's own path".
- **`ci.sh compliance` failed after the first merge.** `decisions.py` read
  `design/decisions/0060-...md` inside `missing-paths.json` as a citation, and likewise in
  my test fixtures. Fixed by adding both files to its `SELF` list. Cause: I did not run
  `compliance` until after the merge. The rule says to run it when a file a matrix cites
  changes, and the compliance README did change.

## The work product

- **`docs_check.py` (about 400 lines) holds four checks plus the plan-item parser that
  `indexes.py` imports.** The parser (`item_spans`, `own_text`, `groups`, `extent`)
  belongs in its own module, `tools/plan_items.py`. Two tools now depend on it, and B4,
  B12 and a future `adhoc.py` would too. Worth doing when the next consumer appears, not
  now.
- **The ratchet files are two different JSON shapes with the same semantics.** Both lists
  only shrink and both fail on stale entries, but each was written separately. A shared
  `ratchet.py` (load, diff, prune, messages) would serve the release check's
  `ratchet.json` too. `check_deps.py` has no `--prune` yet. Small, and worth doing with
  B11.
- **The review index's Subject column comes from the report's own `Index:` line.** This
  edited the frozen reports. The alternative, a declarations table in the README, would
  have kept one shared hotspot. I still think per-report lines are right (AW-32).
- **The manifest reconfigure in `deps` (the lead's question).** The cost is real: 75 s
  after any merge that touches CMake, inside a stage that is otherwise under 10 s. Only
  `check_deps.py build/linux-gcc` needs the manifest, and only for the component kinds
  and DEPS. Everything else in `deps` (documents, indexes, tool tests, foreign includes)
  reads the tree. Better:
  1. Run the tree-only checks first, so they report in about 5 s whatever the manifest
     state.
  2. Make the manifest a configure-free artefact. `cmake_tests.py` already interprets
     the tree's CMake for test names. Extending it to `vtr_library(... KIND DEPS)` would
     let `check_deps.py` read DEPS from the CMake files directly, with no configure.
     `cmake_tests.py --self-test` would hold it honest against a configured tree.

  Option 2 removes the 75 s entirely. It is worth a 13h tool-gap item. Until then the
  reconfigure is correct: a stale manifest silently checks old DEPS, which is worse than
  slow.
- **Tests.** The `Tree` classes (the live tree matches its ratchet, indexes are current)
  duplicate the `deps` checks. They make the unit-test run fail on a stale tree, which
  makes their mutation oracles noisy, so the specs exclude them with `-k`. They could be
  dropped; I kept them so `unittest discover` alone catches a stale index.

## Scripts and tools

- **`indexes.py declare REPORT IDS SUBJECT`**: writes or replaces a report's `Index:`
  line. It would have replaced 84 calls. Generally useful when a reviewer lands a report.
- **`indexes.py diff-hand`**, or a `--compare COLUMN` mode: generated cells next to the
  current README's cells for the rows that differ. This is what `proto.py` did; I ran it
  six times and filtered the output with `grep -A1` by hand.
- **`check_deps.py --list-foreign` and `--prune`**: print and shrink the B8 ratchet, as
  `docs_check.py --prune` does for paths. I generated `foreign-includes.json` through an
  inline script and a hand Write.
- **`mutate.py --spec` runs each mutation serially**, about 1 s per Python mutant. That
  was fine here: 42 in about a minute. A `--jobs N` mode for `cmd` oracles would help
  bigger specs, though parallel mutants of one file need copies, so this is not trivial.
- **`ci.sh deps` hides its progress.** Its "configuring again" line goes only to the log
  unless `VTR_CI_VERBOSE=1`, so a run that takes 80 s instead of 8 does not say why. The
  stage's summary line should carry it.
- **The hook's false positive** (above): `no_shell_edits.py` should resolve the write
  target of `json.dump(..., open(PATH, 'w'))` and allow scratchpad paths, as it does for
  redirects.

## Instructions

- **The brief said** "a ticked item with `partial:`/`untested` text, **or with unticked
  sub-items**, fails". That contradicts A7's form and `vtr-worker.md`'s "Each gap left is
  an unticked sub-item under it". The lead fixed it when asked. A brief that restates a
  rule should quote the rule's file.
- **`vtr-worker.md`**: "Read a file (a few lines are enough) before you Edit or Write it"
  turns a bulk mechanical edit across N files into 2N calls. Allowing a reviewed
  generator script for such edits, or a sanctioned `tools/` writer, would cut that. The
  hook forbids the script route entirely.
- **`vtr-worker.md`**: "run `tools/ci.sh compliance` when your branch or the merge
  changed a matrix or a file one cites". I changed `research/protocols/compliance/README.md`
  and did not run it until after the merge. The rule was clear; I applied it late.
- **The `.claude/rules/tests.md` convention** ("keep the mutations in
  `tests/mutations.json`") arrived mid-task with C2. For tools there is no component
  `tests/`, so I used `tools/tests/<tool>_mutations.json`, as 13h's "a spec beside its
  tests" says. The rule should name the tools' form.

## Recommendations

- [script] `cmake_tests.py` reads `vtr_library` kinds and DEPS, so `check_deps.py` needs
  no configure and `deps` stays under 10 s after merges. Until then, run the tree-only
  checks before the reconfigure.
- [script] `indexes.py declare` and a compare mode; `check_deps.py --prune`; a shared
  `tools/ratchet.py`.
- [code] Move the plan-item parser out of `docs_check.py` into `tools/plan_items.py` when
  a third tool needs it.
- [script] `ci.sh deps` puts "reconfigured: FILE was newer" on its summary line.
- [script] `no_shell_edits.py` allows inline Python whose write target is outside the
  checkout.
- [prompt] Split a wave-3 check item into "mechanical checks" and "generators with a
  grammar" (here, the review index). Quote rule text instead of restating it.
- [rule] `.claude/rules/tests.md` names `tools/tests/<tool>_mutations.json` for Python
  tools.
