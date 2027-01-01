# Self-review: tools B88, B89's rest, B90, B93, B96 and B97

- **Date:** 2026-12-31. **Branch:** `hv-lanes`, from `ac6532f84` (B96) on.
- **Merge:** written before it, as the lead asked for one report with this file in it.

## Process

B96 was looked for in the logs and not only in the code: 20,672 kept logs of all
worktrees, read by the old `check.outcome` and by the new one. 36 answers differ. That
showed the third kind, tests that a CMake file disables (29 of the 36): ctest says "Not
Run" and ends with 0. It also bounds what the repair can break: no log changed that had
passed rightly. The fourth kind, a stage of `run.py` that counts a partly skipped program
as passed, came from asking who else reads ctest's status.

## Inefficiency

- The item said 3 to 4 s for each component (B90). It is that for one call, and five
  components in the same call take 1 s more. One measurement was all the design needed.
- Three commits were refused for what a check of a second finds: two for a mutation entry
  whose quote my edit had broken, one for a line over 100 characters. The worker's file
  says it already ("run `--check-spec` right after the edit"), and I had just written this
  sentence when it happened the second time.

## Rework

- The dry run after a build took the build's own exclusive turn at first (B88).
  `ci/stale.py` makes eight of them side by side, which would then have waited for each
  other. Listing the callers of `stale_steps` showed it. They share a turn now.
- `callers.py` answered "too many" for 42 of 120 entries tried. With the component's own
  calls first it is 9.
- B97 made one call of two in `cli.py` and broke the quotes of three old entries, which
  are two now. Both ran again before the commit, and B97's own note named them.
- Of 67 new mutation entries four did not do their work at first (three survived, one
  hung), each time because a case or a line of the fixture was missing, not the code.
- The refusal of a disabled test said only that ctest never runs it. I had written here
  that five tests run nowhere, and looked before I left it: each has a twin in a network
  namespace, which the refusal names now.

## The work product

- B89 helps less than its text hopes. Three of the four checks read the whole tree, so
  after a repair they run again; only "users compiled", which reads code alone, is spared
  by a repair of a document. To spare the others each would have to say what it read, as
  the tests do.
- B90 makes `commit_checks.py` refuse a changed public header without its guide, its
  README's line or its CHANGELOG's. So these go into the commit of the header, and can no
  longer follow in one of their own.
- B88 does not see a ninja by hand that begins after ours.
- `check.py gate net-linux --only tests` was run for B96, which builds: the brief said
  Python alone, and the rule for tools asks for a real gate after a change to `check.py`.
  I followed the rule without asking.

## Recommendations

- **rule:** a change to what counts as passed is tried on the kept logs of all worktrees,
  old judge against new, before it is committed.
- **script:** that comparison is 20 lines of scratch now. If a second change of `outcome`
  comes, it should be a command.
