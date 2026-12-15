# Self-review: tools batch 3 (mutate, footprint, check.py, fuzz_replay)

- **Date:** 2026-12-15
- **Task:** tools batch 3, Python-only: the 2026-12-15 self-review requests for
  `mutate.py` (several `--spec`, `--list`/`--estimate`/`--dry-run`, per-spec summaries,
  comment-only `--since`, the survives-why check, `--check-spec --changed`),
  `footprint.py` (`--workdir`, section sizes), `check.py` (`test --like`,
  `--component-set`, `--skip-missing`, `build --lib`, `lint --changed`, gate lines per
  component, filter usage) and `fuzz_replay.cpp`'s counts.
- **Plan items:** `plan/tools.md`, the 12g NTP offset and RTC, every-version, adversarial
  reviews, review-fixes and 12g (e) headings.
- **Branch:** `worktree-agent-af34c3df8a1096d9b`, last work commit b9ccb1d9.
- **Merge:** 149506ae, no conflicts and no fixes. The lead's note: after the merge,
  `mutate.py --since HEAD^1 --estimate` selected 615 entries (~3.9 h). The cause is in
  "Scripts and tools" below.

## Process

The order was right: footprint first (the smallest item, committed in about 15 minutes
with its spec run), then mutate, then check.py, then fuzz_replay. What I would change:

- I'd write the mutate tests that run the tool in a fixture repository
  (`EveryTrackedSpec`) before touching `cli.py`'s `main`. The rewrite of `main` (groups per
  spec, the baseline per spec) broke the `since_state` tuple, which only the fixture
  repository's tests caught, after the CLI tests had passed.
- I'd run the survives-why check over the whole tree before choosing its regex. I did
  that (a scratch scan of every spec's `why`), and it found seven real misses and
  calibrated the pattern so that whys about the tool's own handling of survivors ("an
  expected survivor fails the run") stay quiet. That scan is what made the check usable
  in `ci.sh deps` on its first commit, and it should be the standard first step for any
  new spec check.
- Starting the 20-minute `mutate_mutations.json` run in the background, then doing the
  check.py work (whose files the mutate oracle does not read), worked. The one thing I
  had to remember was not to `git add` while a mutant of `tools/mutate/*.py` was in
  place: a commit then would have captured a live mutant. Nothing enforces that.

## Inefficiency

- **Two 20-minute mutation runs.** `--since main` selected 130 entries of
  `mutate_mutations.json` and 94 of `check_mutations.json`, because every old entry's
  file changed. Each run found one survivor, and each fix took a 30-second `--match`
  rerun. Waiting for the runs was most of the session's wall time. A cheaper order would
  have been to run only the added entries first (`--since main` plus a `--match` on the
  new whys), then the old ones once.
- **Docstring reflow by hand.** Inserting one paragraph into `check.py`'s docstring
  meant six Edit calls to re-wrap the lines after it at 92 columns. A reflow helper,
  or keeping docstrings as one sentence per line, would have saved that.
- **The estimate test's `--match 'one|two'`** matched an entry through its `cmd` field,
  because `str(None)` is "None", which contains "one". That cost one rerun. `select`
  reading `str(m.get(k, ''))` turns a missing field into "None"; it should skip a None.

## Rework

- **`since_state` unpacking:** I changed the tuple from 2 to 3 fields in `main` and
  missed the reader in `load_selection`. The cause was a missed caller in the same file.
- **Stale spec entries after my own rewrite:** 8 in `mutate_mutations.json` and 3 in
  `check_mutations.json` (`touched_specs` moved into `tools/mutate/spec.py`), plus 2 more
  when the gate's test loop moved into `gate_tests_on`. `--check-spec` showed all of
  them in seconds, as intended.
- **Two survivors:** `code_changed`'s "both sides untokenizable" branch had no test, and
  the `--component-set` prefix test's fixture had the decoy test in `DIRS` but not in
  `KNOWN`, so the mutant had nothing to take in. Both were wrong fixtures, not wrong
  code.
- **The lead made no fixes after the merge.**

## The work product

- **`check.py` is 1,350 lines** and still holds the gate. I moved the per-preset test step
  into `gate_tests_on`, but I did not move the gate code out into its own module (the
  "code, later" item). That is worth doing at the gate's next change; the move would make
  `tools/tests/test_check_gate.py` and `test_check_select.py` import a smaller module.
- **The estimate's constants** (30 s rebuild per host mutant, 120 s per image, 60 s per
  boot) are guesses, and the plan says so. Measured per-preset times would make
  `--estimate` worth trusting for QEMU-heavy specs.
- **The survivor check is a regex over prose.** It works on today's 3,200 whys, but it is
  a convention check, not a semantic one. A spec field such as `"reason": "unreachable"`
  would be sturdier, but it is not worth a migration now.
- **`fuzz_replay.cpp`'s test** compiles the file with g++-14 against a stub, so it needs
  no CMake change and runs in 2 s. I checked every `vtr_fuzz` CORPUS statically
  (80 targets, all non-empty directories) but rebuilt no replay binary. A wrong path
  added later fails its test, which is the point.
- **The seven `"expect": "survives"` additions** in other components' specs were the
  right fix, but they made those entries "added" for every later `--since`, and their
  oracles are QEMU images. See below.

## Scripts and tools

- **Why `--since HEAD^1` selected 615 entries after the merge.** On a merge commit,
  HEAD^1 is main's previous tip, and HEAD^1 is an ancestor of HEAD, so the merge base is
  HEAD^1 itself. Comparing against the merge base would change nothing. The diff is the
  whole branch: 32 files. Of the selected entries:
  - 289 are entries whose mutated `file` changed: the tools' own specs. They are
    legitimately affected, but I had run all of them at the branch tip.
  - 133 are `cmd` entries whose command is `tools/check.py test ... -p qemu-...`
    (cortex_m, riscv, cxxabi, unwind and others). `oracle_inputs` treats every word with
    a `/` as an input, so a change to `tools/check.py`, the runner, selects every one of
    them.
  - The 7 entries whose `"expect"` I added count as new.

  So `--since` did what it says, and HEAD^1 is the wrong question after merging a worker
  branch whose specs the worker already ran at its tip. The question is what main's side
  changed under the branch, which is `--since HEAD^2` (the branch tip): here main's side
  was one README commit, so it selects nothing. Two changes would fix it:
  1. **The rule:** after merging a worker who ran `--since main` after their last merge
     of main, the lead runs `mutate.py --since HEAD^2`, not HEAD^1. HEAD^1 stays right for
     a merge whose branch did not run its specs.
  2. **The tool:** a `cmd` word that is `tools/check.py` (or `python3 tools/check.py`) is
     the runner, not an oracle input. Take the named test's sources instead, as a `test`
     entry's are. That alone drops the 133 QEMU entries from any change to `check.py`.
- **A guard against committing during a mutation run.** I checked by hand that no mutant
  was in place before each `git add`. Proposed: a pre-commit hook, or `check.py`, refuses
  a commit while `build/mutate/lock` is held, naming the PID.
- **A static check of fuzz corpora.** I wrote a 15-line scratch script that resolves each
  `vtr_fuzz` CORPUS and checks that it is a non-empty directory. It belongs in
  `check_release.py` (input: the tree; output: one line per bad corpus), so a wrong path
  fails at deps, not at the test.

## Instructions

- **The brief's "Merge main whenever it moves"** — main moved twice during the session.
  I merged only before reporting, because both mutation runs were long and a merge
  rewrites files under a run. The brief could say "between runs".
- **`vtr-worker.md`'s "After a code edit, rerun a spec with `--spec F --since main`"** —
  correct, but for a tool whose every file changed, it means rerunning the whole spec.
  The cost was known from `--estimate` (22 min) before starting, which is what that
  option was for.
- **The `merge-worker` skill** names `--since HEAD^1` after a merge (from the 12g NTP pool
  item). As shown above, that is the wrong revision when the worker already ran its specs
  after merging main.

## Recommendations

- **skill (merge-worker):** after merging a worker who reports a `--since main` run made
  after their last merge of main, run `mutate.py --since HEAD^2 --estimate`, then run
  it; use HEAD^1 only for a branch that did not run its specs.
- **script (mutate since.py):** in a `cmd` oracle, treat `tools/check.py` as the runner
  and take the named test's sources as the inputs.
- **script (mutate spec.py):** `select`'s `--match` skips a None field instead of matching
  the string "None".
- **script (check_release.py):** check that every `vtr_fuzz` CORPUS names an existing,
  non-empty directory.
- **hook or script:** refuse a commit while the tree's mutate lock is held.
- **code:** move the gate out of `tools/check.py` at its next change (already in the
  plan); replace the estimate's guessed constants with measured times (an open sub-item).
