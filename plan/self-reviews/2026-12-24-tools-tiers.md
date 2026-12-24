# Self-review: the tiers fit their budgets (E28, E9, E10, E16)

## 1. Header

- 2026-12-24. `plan/tools.md` E28's open sub-items (outer's dependents, the last line's
  fit, deps' tool-test reach), with E9, E10 and E16 added by the lead.
- Branch `worktree-agent-a4df548e886652e07`, from main aa98559f7. Merged as ff499de5e,
  then the follow-up 4c33dab9a merged as 0e3f0743a.
- The lead's notes: the intent review of the first report said "letter only". The lead
  turned down plans that passed by spreading the last line over several 60-minute runs.
  It then directed three reworks: one cold run with every preset present; the shares
  cut, which I proposed and the lead chose; and the same shares for tidy, fuzz and the
  tree stages. No conflicts. The merges of main were done on the branch.
- Built under "no builds": another worker held the build slot all session. Every claim
  rests on fixture tests, mutations, and the logs and ledgers of the main checkout's
  `build/`.

## 2. Process

- I read the owner's two quoted directions and still designed the first last-line plan
  as "several runs, one per group". The budget words ("not a point where you restart
  testing") ruled that out, and I read them as being about outer only. Had I asked
  "does this end inside 3,600 s cold, in one run?" before writing E28's reading, the
  first two reworks would have been one.
- The right order, known now:
  1. Price the floor with `cost.py`.
  2. See that it is about three times the budget.
  3. Propose the scope plus the shares mechanism in the first report, with the cut
     named.
  4. Build them.
  Instead, the scopes landed first, then the estimate showed they were not enough, then
  the shares, then the shares for the other stages. That was four reports where two
  would have done.
- What went well: running the tool tests in an empty cwd. It found the one test that
  depended on the cwd (`test_check_list`) at once. Recording reads (sitecustomize)
  rather than keeping a hand list made the `--affected` selection checkable.
- Mutation entries were written right after each test, and the proposal files under the
  scratchpad with `--append-to` worked well. One survivor (the fingerprint refresh)
  exposed a real gap in the fixture: it had no round that stopped part way. The new case
  covers it.

## 3. Inefficiency

- Each `commit_checks.py` took 2 to 2.5 minutes here: check-spec 65 to 70 s and tool
  tests 53 to 66 s, every time `tools/ci/` changed. Commits of tool code are not the
  "2 s, 11 s" the agent file says.
- `ci.sh deps` ran five times, at 142 to 175 s each. Each run was after a merge or a
  tools/ci change, which selects every tool test. That was required, but most of the
  repetition came from merging main three times in the last hour.
- A trailing `tools/indexes.py check` in the same command as `ci.sh deps` got the whole
  command moved to the background at 180 s. That cost a turn. Long and short checks
  belong in separate calls.
- Shell-edit hook refusals: a scratch JSON written by inline Python and a one-element
  spec extraction were both blocked. They had to be redone with Write. The hook does not
  tell scratch-only reads that print from writes.

## 4. Rework

- **The last line's plan, three times** (several runs, then one run with scopes, then
  shares), and then the shares extended. Cause: reading the budget direction as
  outer-only, and reporting a plan that was over budget as a lead's choice instead of
  building the cut with it.
- **`rewrap.py`** refilled `run.py`'s docstring at 100 columns (py_lint's width), not
  the 90 that the docstring is wrapped at. Earlier in the batch it broke an old E28
  paragraph the same way. Both were refilled by hand.
- **Stale mutation entries.** New code duplicated lines that stage_dependents had
  (`done += [...]`, `left = cut + left`), and the shares moved others (the fuzz formula,
  interop's `must_run`). Seven or more entries were rewritten with multi-line `from`s.
  Cause: `stage_shared` was written as a near-copy of `stage_dependents`. A shared
  round loop would have avoided both the duplication and the stale entries (section 5).
- **README conflict.** A `git checkout --theirs/--ours` resolution lost hunks. It was
  recreated with `git checkout -m` and edited.
- **Test arithmetic.** The first `Share` fixture's comments assumed 1 s tests. With no
  costs, `cost.test_seconds` defaults to 2 s. The tests passed by margin. I fixed it by
  giving the fixture explicit costs, but a test whose comment is wrong passes for the
  wrong reason.
- **A ratio I could not trust.** The asan estimate's ×7.55, from 10 real compiles, went
  into the table before I questioned it. It is now a 2-to-3 range with a measure
  command, which is still not a measurement.

## 5. The work product

- `stage_shared` and `stage_dependents` share their round loop line for line: predict,
  choose, run, refresh the ledger and fingerprints, cut at 'left'. One function taking
  (groups, order, deadline, preset, tag) would halve both, and would let one mutation
  set cover both. Worth doing in the next tools batch: run.py is about 2,200 lines.
- `AHEAD` is a module global that `main()` sets. It works, but a stage reads tier state
  through it. Passing the remaining stages in the deadline object (a `Deadline` with
  `ahead`) would be explicit, and would make `share()` testable without patching.
- The weights in `LAST_SHARES` are guesses. Shares that are not fitted can starve a tree
  stage (one unit) at every run. The first cold last line's per-stage times should set
  them, perhaps automatically from `build/ci-logs/` (section 6).
- Tidy and standalone units are not predicted, so a share's end kills work in flight.
  Recording each unit's seconds in its ledger entry would cost one field.
- test_ci_dependents.py now holds both the dependents and the share tests (about 500
  lines). Splitting `Share` into test_ci_shares.py is a cheap move.

## 6. Scripts and tools

- **`tools/ci/cost.py plan --tier last-line`**: per stage, the scope's test count, its
  build CPU-s, and its share and fit at the current weights. Output: one line per stage
  and a total. I built the E28 table by hand from `cost.py estimate` plus scope counts,
  run three times as the scopes changed.
- **`tools/ci/run.py last-line --dry --shares`**: prints each stage's share at a given
  budget, and what its scope would take first. This would have checked the weights
  without a fixture.
- **A test-seconds report per preset**: the longest tests in a preset's
  CTestCostData.txt, for a test over a minute. I grepped `fmath_test` across four trees
  by hand to file F14.
- **`mutate.py` lacked a "rewrite stale from"** helper. When `--check-spec` reports a
  `from` that now occurs twice, it could propose the shortest unique multi-line `from`
  around the old line. I did this by hand five times.

## 7. Instructions

- vtr-worker.md, "Commits and gates": "It runs the plan, document, index, decision,
  Python and mutation-spec checks that the change needs (2 s, 11 s with a test file)."
  This is wrong for tool code: 2 to 2.5 minutes when `tools/ci/` changes, because the
  tool tests run whole.
- `.claude/rules/tools.md`: "`tools/lint/rewrap.py FILE LINE` refills a docstring or
  comment paragraph." It does not keep a docstring's existing width; it fills to 100.
  The rule should say it does, or rewrap should keep the paragraph's width.
- The brief quoted the owner's budget words, but the brief's item 2 still said "fit to
  3600 s (estimates, build-free levers)". That read as estimate-and-report, not build
  the cut. A brief for a budget item should say what to do when the floor exceeds the
  budget. The rule "When the floor is over the budget, the scope is wrong" is in the
  agent file; it applies here as "build the cut, report it", not "report the overage".

## 8. Recommendations

- rule (vtr-worker.md): correct commit_checks' cost for tool code: about 2 minutes when
  `tools/ci/` or a shared tool test changes.
- script: `rewrap.py` keeps the width a docstring or paragraph already has (or takes
  `--width`).
- agent (vtr-worker.md, "Designing the change"): a budget item whose floor is over the
  budget builds the cut in the same report, with the cut and its alternatives named for
  the lead, rather than reporting the overage.
- code (tools/ci/run.py): one round loop shared by `stage_dependents` and
  `stage_shared`; `AHEAD` moved into the deadline; unit seconds in the tidy and
  standalone ledgers; `Share` tests in a file of their own.
- script: `cost.py plan --tier last-line` (shares and fit per stage), and a
  per-preset longest-tests report.
- prompt (worker briefs): a brief that bars builds says which claims it expects to stay
  unproven ("the first real last line is the shares' first run"), so the report's gaps
  are expected rather than found.
