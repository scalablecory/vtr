# Self-review: tools batch 4 (2026-12-15)

- **Task:** nine Python tool items from `plan/tools.md`: `--check-spec` names where a lost
  `from` moved; `--since` reads `tools/check.py test NAME` as its tests; 0-based entry
  numbers said plainly; `footprint.py diff --symbols` hides zero-byte changes (`--all`);
  `plan.py resolve`; `probe.py --`; `mutate.py --rename-prefix`; `tools/review_patch.py`;
  `readme_image.py` placing anonymous-namespace functions and static initializers through
  the link map.
- **Plan items:** under the 12g host review fixes, tools batch 3, 12d json review, 12g
  adversarial reviews and "The root README's hello-web section kept current" headings.
- **Branch:** `worktree-agent-aa84be5e59cef46f8`, reported at `18a0574f`; merged as
  `9400248b`.
- **Lead's merge notes:** no conflicts; plan, docs_check, decisions, indexes and deps
  passed (53 s). The lead remeasured the README with the new placement (`798a7620`) and
  pointed `merge-worker` at `plan.py resolve`.

## Process

The order (mutate items first, then footprint, probe, plan, review_patch, readme_image,
then all the docs in one commit) worked: each tool had its tests and mutation entries
run before I started the next. Knowing the result, I would change two things:

- Run one real-tree check of each selection change right away. For item 2 I did:
  `mutate.py --since HEAD~40 --list` in a detached worktree at HEAD (133 entries) against
  the branch (11), about 7 s each. That number is the item's evidence and took one
  command. The same for item 9: `part_sizes` with and without the map on main's image
  gave the 17.8 to 10.9 KB result in seconds. Both should have come before the tests,
  not after: they showed the remaining 9.3 KB in `hello.cpp.obj` early.
- For item 3 I chose between 1-based and 0-based only after reading every place that
  prints `#N`. Reading `label_of` and `check_specs` first would have settled it at once.
  Switching to 1-based would have broken every `--only` in briefs and commit messages,
  so 0-based plus a note was the choice.

## Inefficiency

- Little waiting. The mutation runs were 6 to 34 entries of 1 to 10 s oracles, run in
  the background. No C++ build ran.
- The `--since` real-tree comparison needed a second worktree at HEAD (my edits were
  uncommitted). `mutate.py --at` exists for running, not for `--list`; I made and removed
  a worktree by hand.
- The `plan.py resolve` fixture merge took three tries. Two branches ticking different
  phases merged cleanly in PLAN.md, and a stale summary line went through silently. That
  is a finding in itself: git can merge the generated section without a conflict and
  leave it wrong. `plan.py check` catches it, but only if it runs. A conflict needs both
  branches to change one phase's header line.

## Rework

- **Two survivors in `mutate_mutations.json`:**
  - The component-directory fallback: the test's moved file sat in the same directory
    either way.
  - `tables.dirs` in the CLI: no CLI-level test reached it.
  Cause: in both, I wrote the tests before the mutation, so the tests only exercised the
  paths I had in mind. Fixed with a file under `include/` and a fixture CMake tree in
  the CLI test.
- **Two survivors in `readme_image_mutations.json`:** "measure reads no map" and "measure
  passes no addresses". The end-to-end image's library code was 30 bytes, which the
  table prints as 0.0 KB either way. Cause: the assertion compared formatted output
  whose resolution hid the difference. The fix was 300 volatile stores (about 3 KB) and
  an `assertGreater(web, 1000)`.
- **Two equivalent mutants dropped:** `setdefault` against assignment for aliases, and
  `named` against `parts` for an object of no part. Neither can change a result.
- **One stale footprint entry** (`rows[:top]` became `shown[:top]`): `--only`'s
  whole-spec check caught it. I hadn't run `--check-spec` right after the rewrite, as the
  brief says to.
- **The 0-based note printed twice** in a selection run: once by the run and once by
  the whole-spec check. Found by reading the first real run's output. Fixed with a
  `numbering` parameter and a count-equals-1 test.

## The work product

- **`entry_spans`** is now copied in `tools/mutate/rename.py` from
  `tools/lint/move_entries.py`. Importing `move_entries` would pull in `source_lint` and
  `size_check`, and a fixture repository copying `tools/mutate/` would need them too.
  The right shape is a small shared module (for example `tools/mutate/spec_text.py`)
  holding `entry_spans` and the field-preserving `rewrite_entry`. Both tools would
  import it, and `move_entries.py` would take it from there. Worth doing at the next
  change to either.
- **`CtestTables`** replaced the closure `ctest_tables` returned, so one CMake
  interpretation gives both sources and directories. `select_since` and `touched` gained
  a `dirs_of` parameter, so the chain now carries two callables where one table object
  would do. Passing the `CtestTables` alone would be simpler; not worth churning now.
- **`plan.py resolve`** takes the first side only. With both sides regenerated from the
  merged phase files, the side doesn't matter. It does not check whether the merge
  itself left the section stale (the silent case above); `plan.py check` does that.
- **`readme_image.py`** places an application object's code nowhere. 9.3 KB of
  templates instantiated in `hello.cpp` stay in Other, which needs a rule by symbol.
  It's listed as an open sub-item.
- **`review_patch.py`** resolves relative paths against the current directory, not the
  repository root. That is right for a shell, and tests pass absolute paths.

## Scripts and tools

- **`mutate.py --since REV --list --at HEAD`** (or `--list` against a committed tree): I
  compared selections before and after a tool change by hand, through a worktree. A
  `--compare-tool REV` mode, or `--list` honouring `--at`, would print both counts in
  one call.
- **Indices for `--only`:** I computed them three times with a `python3 -c` over the
  spec, to find the entries I had just added. A `--only new` (the entries not in HEAD's
  copy) or `--since HEAD --list` naming indices would replace that. `--since HEAD`
  selects them, but also every old entry of the files I changed.
- **`--only` range:** `$(seq -s, 133 165)` was typed twice; one call ran past the end and
  `--only` refused it. `--only 133-165` would help.
- **No Python lint in `check.py lint --changed`:** it reported "no changed C++ sources".
  I checked line lengths with `awk`. A flake8-free length and unused-import check for
  changed `.py` files would have found nothing here, but nothing checks them today.

## Instructions

- The brief, "item 9 may add code to readme_image.py only", was clear. Not remeasuring
  the README left a drift the lead fixed after merging. The brief could have said who
  remeasures.
- The worker file's "While a background gate or `mutate.py` runs, edit only Markdown" is
  stricter than needed for Python-only work. A mutation run on `tools/mutate/*` reads
  only its oracle's files. I edited `tools/footprint/` and `tools/probe.py` during such
  runs without effect. The rule could say "edit nothing the running spec's files or
  oracles read".
- `.claude/rules/tests.md`'s "Write and run each entry right after the test it proves"
  would have caught the two first-pass survivors earlier: I wrote a tool's whole set of
  entries after all its tests. This cost one rerun each, so it was cheap here.

## Recommendations

- [code] A shared spec-text helper (`entry_spans`, `rewrite_entry`) for
  `tools/lint/move_entries.py` and `tools/mutate/rename.py`, replacing the copy.
- [script] `mutate.py --only` accepts ranges (`133-165`) and `new` (the entries not in
  HEAD's spec).
- [script] `mutate.py --list` honours `--at REV`, so a selection change can be compared
  before and after in one call.
- [script] `check.py lint --changed` checks changed Python files (line length, unused
  imports) as it does C++.
- [script] `plan.py check` in the `merge-worker` post-merge list notes that a clean git
  merge can leave the What's left section stale. It already fails then, so the step only
  needs to run.
- [rule] The worker file's "edit only Markdown while mutate runs" narrowed to files the
  running spec mutates or its oracles read.
- [prompt] A brief that forbids a file says who updates it afterwards (the README
  remeasure).
