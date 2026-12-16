# Self-review: build-target labels check, readme_image bound and layout

- Date: 2026-12-15
- Task: three plan/tools.md items. The first was `build-target:` labels on the interop
  tests and a check for tests without one. The second was `check.py gate A,B`. The third
  was a bound on readme_image's "Headers and alignment" row and a `layout` mode.
- Branch: worktree-agent-a517fc0f1d00809d0. Merge commit: f3d1dbbe.
- Lead's merge notes: no conflicts; plan, docs_check and deps passed; pushed.

## Process

What went well: I read `check.py`'s `test_build_targets` and `ctest_file_command` before
writing the check. The check therefore reuses check.py's own decision: "would this test
build the whole tree". A bare search for a label would have flagged the roughly 170
`m1_sim_*` tests. check.py already resolves those through `CTestTestfile.cmake`.

What I would change:

- **Check whether an item is already done.** I found that item 2 (`gate A,B`) had landed
  (commit 413030ef) only because I came across `GateSeveral` in a test file while reading
  for item 1. Grepping the tree for the item's command would have settled that in one
  step.
- **Look for existing tools first.** `tools/tests/build_target_labels.py --unlabelled`
  already existed. Searching for "build-target" across `tools/` would have found it at
  once; I found it by listing `tools/tests`.
- **Prototype against the real build first.** I ran `layout` against main's built
  `hello_web` before writing its tests, and that showed the real section layout. It should
  stay the first step for any tool that reads binaries.

## Inefficiency

- **First ctest listing.** Configuring linux-gcc in a fresh worktree took about a minute
  in the background, and that was fine. Listing the unlabelled tests took one ad-hoc
  inline Python script over ctest's JSON. The existing tool's `--unlabelled` mode would
  have done the same.
- **Mutation rerun.** `mutate.py --since main` on readme_image's spec selected all 81
  entries, because the oracle file changed. It took a few minutes in the background, and
  nothing was lost.

## Rework

- **A test that killed nothing.** Mutation #5 (`--prune` hides a new unlabelled test)
  survived. The test's ratchet had no stale entry, so the prune branch never ran. I fixed
  the fixture. Cause: I wrote the test without tracing which branch it reaches, which
  `tests.md` asks for ("trace the path its test's input takes").
- **Duplicated lines made two entries stale.** `layout`'s argument handling copied two
  lines from `cmd_measure` (`efi = a.efi or ...` and `if not os.path.exists(path):`). Two
  old spec entries then matched twice. `mutate.py --check-spec` caught it at once. I
  reworded the lines rather than sharing a helper. A helper would be better code, but it
  would have rewritten every old entry's `from` text.
- **Survivor on the ELF magic check.** The mutant that removes the magic check survived:
  a non-ELF input of `'x' * 100` is refused later, by the section-table bounds check. I
  added a 32-bit-class variant of a real ELF fixture.
- **Existing tests hit the new bound.** The Measure fixture's 1.2 MB file is nearly all
  "headers", so every existing Measure test failed the new bound. One drift test used a
  9,999-byte file, smaller than its rows. I patched the bound in `setUp` and wrote
  dedicated bound tests. That is sound, but a fixture whose rows add up realistically
  would test more.
- **Own commit missed.** The rule says an old defect gets its own commit. I folded the
  overlong-line fix in `test_check_targets.py` into the feature commit, because it was in
  the same diff hunk and interactive staging is unavailable.

## The work product

- **Where the check lives.** It is in `tools/tests/build_target_labels.py`, a file in the
  tests directory that `ci.sh deps` now runs as a check. It belongs in
  `tools/check-deps/`, beside its ratchet. I left it in place so the mutation oracles in
  `check_mutations.json` keep their path. A move with `mutate.py --rename-prefix` is a
  small upkeep item.
- **The `build-nothing` label.** It is a new convention, documented in `cmake/README.md`
  and the cmake rule. `allocators_make_refused_*` still uses
  `build-target:allocators_arena_test` for the same purpose. It should switch, for
  consistency.
- **The ratchet.** 33 tests are held. Most are footprint gates written as
  `add_test(... footprint.py check $<TARGET_FILE:X> ...)` with `LABELS footprint`. A
  `vtr_footprint_check(NAME TARGET ARGS)` helper that adds the label would empty most of
  the ratchet. That is worth doing as the open sub-item.
- **`layout`'s padding figure.** It uses `min(virtual size, file size)` per section, so a
  section whose virtual size exceeds its file bytes (`.data` with `.bss`) counts its
  trailing file padding as content. The figure is approximate. The output does not say
  so.
- **`elf_sections` on a damaged name table.** It raises `ValueError` from `names.index`
  instead of returning None. That is untested.

## Scripts and tools

- **`ctest_json.py PRESET [--labels] [--command] [--match RX]`**: an ad-hoc one-off
  listed ctest tests with their labels and commands. A script would print one line per
  test with those fields. Several tools parse ctest's JSON each in their own way:
  `check.py`, `build_target_labels.py` and `cmake_tests.py`.
- **`mutate.py --only new`, run before the commit.** This worked well. The "0 of N"
  hint for `--only branch` was not needed.
- **`rewrap.py` and docstrings.** It refuses a docstring paragraph with a hanging indent
  ("not in a paragraph of prose"), which is the usage-block style every tool docstring
  here uses. I wrapped it by hand.

## Instructions

- **The brief's own words.** "find how check.py test maps a test to its build target" was
  the right pointer. Item 2 was already done, and the brief did not know. The lead could
  run `git log -S` on an item's command before briefing.
- **`.claude/rules/cmake.md`.** It said "Every test so carries a label holding a target's
  name". That was false for about 230 tests, and is still false for the 33 held ones. The
  rewrite now says "Tests so carry labels" and names the check.
- **The "own commit" rule.** The agent brief's "A small old defect in a file you touch
  ... is fixed in its own commit" cannot be met when the fix shares a hunk with the work
  and `git add -p` is unavailable. It needs a stated fallback: commit the fix first, then
  re-apply the work.

## Recommendations

- [script] Move `build_target_labels.py` to `tools/check-deps/` with
  `mutate.py --rename-prefix`.
- [code] Add a `vtr_footprint_check` CMake helper that adds `build-target:` to each
  footprint gate, which empties most of the ratchet. Switch `allocators_make_refused_*` to
  `build-nothing`.
- [script] Add `rewrap.py` support for a hanging-indent docstring paragraph (a tool's
  usage block).
- [agent] Fix the order for an old defect sharing a hunk: fix and commit the defect
  first, then do the work.
- [prompt] Before briefing an item, grep the log for its command, to catch items that
  are already done.
