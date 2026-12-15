# Self-review: tools batch (mutate lock, --since, gate --only and standalone skip, ci.sh usage)

- Date: 2026-12-15
- Task: four `plan/tools.md` items, Python only: a `mutate.py` lock per tree;
  `--touching` folded into `--since` (file or oracle changed); `check.py gate --only` and
  the standalone skip; `ci.sh` with no arguments prints its usage.
- Plan items: `plan/tools.md`, the entries "From the 12g event-log self-review", "From
  the 12g NTP pool self-review", "From the plan find/move tools self-review", "From the
  12g log self-review", "From the 12g display self-review".
- Branch: `worktree-agent-a4bed12d38a72bdac`, final work commit 77c28a4f; merge commit
  11c77800.
- Lead's merge notes: no conflicts. The lead checked that `tools/mutate/spec.py` on the
  branch equals main's (so the leaked mutant, below, never landed), and will add the
  `merge-worker` post-merge `--since HEAD^1` line itself.

## Process

The order was right in the end: the smallest item first (`ci.sh`, about 10 minutes
including its mutations), then `mutate.py`, then `check.py`. Each was committed with its
tests and spec entries. What I would change:

- I would have written every test that runs `mutate.py` as a subprocess in a fixture
  repository from the start, not against the real checkout. I added
  `test_since_takes_no_single_mutation` in `test_mutate_cli.py`, which runs the real tool
  with `cwd=ROOT`. One of my own mutants turned its refusal into a run over every tracked
  spec of the checkout. That is the leaked-mutant incident below.
- For a `cmd` oracle, I would have run the spec right after writing the entries, and run
  `git status` after it. I found the leak only because a later plain unittest run failed
  on a stale `from`. That was about 15 minutes after the mutation run that caused it.
- I read `check.py`'s gate code and `test_check_targets.py`'s gate fake late. The fake's
  `side_effect=lambda n, d, p:` broke when `gate_component` gained parameters. That cost
  one test-run cycle, about a minute.

## Inefficiency

- The first `mutate.py --spec mutate_mutations.json --match ...` run (22 entries) went
  past the 3-minute foreground limit and was moved to the background. I had piped it
  through `tail -15`, so its output file stayed empty until the end, and I read it twice
  for nothing. With `--quiet` the output is short enough without a pipe, which makes it
  readable while it runs.
- `ci.sh deps` took 419 s under `nice` while two build-heavy workers were running. That
  is the price of one run, and I ran it once.
- My first `--match` regex for the new entries was long and hand-written:
  `'lock|since|--since|PID|...'`. It matched 22 entries rather than the 18 I meant. The
  new `--since HEAD` (after `git add`) would have selected exactly the new and changed
  entries. I used it for `check_mutations.json`, and it selected 67 there (23 added, 44
  old on the changed `check.py`): the feature working as designed, at a cost of about 4
  minutes.

## Rework

1. **The leaked mutant.** A mutant of the `--since` single-mutation guard in `cli.py`
   (`if a.file: ap.error(...)` became `if False:`) let `test_since_takes_no_single_mutation`
   run `mutate.py --since HEAD` over every tracked spec in the real checkout. The test
   used a private `VTR_MUTATE_SAVE`, so the lock did not see the outer run. The inner run
   started real mutations of `tools/mutate/*.py`, and the test's 60 s `subprocess.run`
   timeout SIGKILLed it mid-mutant. That left `tools/mutate/spec.py` with
   `if 'expect' in m ...` turned into `if False:`. The original was in the test's
   temporary save directory, which had already been deleted.
   - I restored the file with `git checkout`. It was never committed: the lead confirmed
     the merged file equals main's.
   - I moved that test, and the older real-checkout test
     `test_since_leaves_out_entries_already_committed`, into the fixture repository of
     `test_mutate_since.py`.
   - Cause: a missing rule. A tool's test that runs the tool must not be able to reach
     the real checkout, even through a mutant. Also, SIGKILL on timeout skips the
     restore.
   - The older test had the same latent hazard under the existing `--since is not applied`
     mutant (`keep = list(muts)`), which would have run all of `wait_mutations.json` for
     real.
2. **The scratchpad-root slip.** I wrote my first commit message with
   `printf ... > /tmp/claude-1000/s/218972250727/scratchpad/msg1.txt`, at the shared
   scratchpad root, not in a task subdirectory. A `msg1.txt` from another session already
   existed there, and I probably overwrote it. Then I used the Write tool into
   `tools-lock-since/`.
   - Cause: haste, plus a `||` fallback that I wrongly expected to create the
     subdirectory first. The brief's rule ("scratch files go in a subdirectory ... named
     for your task") was known and not followed.
   - Also, `printf` into a file is the kind of shell write the hooks discourage in the
     checkout. Using Write from the start would have forced the full path.
3. I wrote a no-op `sed -i ... /dev/null` while thinking. The shell-edit hook refused it.
   No harm, but it was noise.
4. Three `check_mutations.json` entries went stale after I rewrote the deps and probe
   lines in `cmd_gate`; `--check-spec` caught them. Rewriting their `from` and `to` was
   mechanical. Two `mutate_mutations.json` entries went stale for the same reason.
5. In the `test_mutate_since.py` fixture, a helper method named `tests` was collected by
   unittest as a test. I renamed it to `table`, after one failed run.

## The work product

- `--since` as one flag is the right shape (the lead agreed). Its cost: on a large
  edited file (`check.py`) it selects many old entries (44). That is correct for "may have
  changed", but it is slow for C++ oracles. A later `--since REV --added-only` could
  restore the old narrow mode if workers find it too slow. Not worth adding until someone
  asks.
- The oracle-input mapping is conservative. Any non-`.cpp` file in a test source's
  directory counts, so one edited model header in a big `tests/` directory reruns every
  entry of that component's test-based oracles. Following `#include`s would be exact, but
  it is more code than the saving is worth now.
- The standalone skip trusts CMake files only. Two kinds of change that would break only
  the standalone build are no longer caught at the gate: a source-only change that
  includes a component reachable in the full tree but not through the declared `DEPS`,
  and a `-Werror` difference that only the standalone flags show. I said this in the
  `tools/README.md` row (the last line's `ci.sh standalone` still builds every library),
  but not in `plan/tools.md`. If it bites, the fix is to also skip only when the
  component's sources are unchanged, which loses most of the saving.
- The lock lives in `apply.py` beside the save directory, which is the right place.
  `take_lock` returns a tuple of (file, holder) rather than a context manager. That is
  fine for one caller.
- `check.py` grew by about 110 lines (to about 1220). Its gate code (`cmd_gate`,
  `gate_component` and the standalone helpers) could move to `tools/check/gate.py` the
  way `tools/mutate/` was split. Worth doing at the next gate change, not now.
- The redundant no-`main` check in `changed_since_main` is kept as an expected survivor.
  Deleting the check and leaning on `git diff ''` failing would have been less clear.

## Scripts and tools

- **mutate.py's test isolation.** Propose that `mutate.py` refuse to run when an
  environment marker says it is inside a tool's own unit test (for example
  `VTR_MUTATE_SAVE` set) and its root is the repository holding that save directory's
  outer run. Simpler: a test helper `run_tool_in_fixture()` shared by the
  `test_mutate_*.py` files, which copies the tool into a temporary repository (the `At`
  and `EveryTrackedSpec` setups already do this, twice).
- **SIGKILL on a test timeout leaves a mutant.** `subprocess.run(timeout=)` kills with
  SIGKILL, so the finally clause never runs. The tests' `run_tool` helpers could use
  `Popen` and `terminate()` first, then `kill()`. Or `mutate.py` could write the original
  next to the target (`FILE.mutate-orig`), so a later `--restore` from any save directory
  finds it.
- **`git status` after a mutation run.** `mutate.py --spec` could end with a check that
  every file it mutated equals its original, and that no other tracked file changed
  during the run. A changed file means a nested or foreign writer, and the summary line
  would say so. That would have shown the leak at once rather than 15 minutes later.
- `mutate.py --since REV` printed nothing for minutes when its output was piped. That is
  not the tool's fault, but the worker brief could say: `--quiet`, no pipe.

## Instructions

- The brief said "Scratch files go in a subdirectory of the scratchpad named for your
  task" and "Write its literal path in a shell redirect". I followed the second and not
  the first. The rule is clear; a hook could enforce it by refusing a redirect into the
  scratchpad root.
- `.claude/rules/tests.md`, "A tool's own mutation spec runs its tests under that tool
  ... keep its environment and its verdict markers out of the tests' failure messages."
  It says nothing about a mutant widening what the inner tool touches. It should say:
  "a tool's test runs the tool on a fixture tree, never the checkout: a mutant may widen
  what it writes."
- The prompt asked me to "decide whether these are one flag or two and say why". That
  was a good brief: it made the design choice explicit, and I recorded the reasoning in
  the tick.

## Recommendations

- rule (`.claude/rules/tests.md`): a tool's own tests run the tool on a fixture tree,
  never the checkout, because a mutant can widen what the inner run writes. Cite this
  incident.
- script (`tools/mutate/`): after a run, verify that the tracked files it did not mutate
  are unchanged, and that the ones it did are restored. Report a foreign or nested writer.
- script (tests): a shared fixture helper for `test_mutate_*.py` that copies the tool into
  a temporary repository, and that terminates before killing on timeout.
- hook or prompt: refuse or warn on a redirect into the scratchpad root.
- skill (`merge-worker`): after each merge, `tools/mutate.py --since HEAD^1 --quiet` (the
  lead is adding it).
- code, later: move the gate code out of `tools/check.py` into a module when it next
  changes. Consider `--since --added-only` only if workers report the broader selection
  is too slow.
