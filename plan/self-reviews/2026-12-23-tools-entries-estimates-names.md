# Self-review: appending entries, their warnings, the estimate, exact names

## 1. Header

- 2026-12-23. `plan/tools.md` A0, A6, A7, A37, A35, F1, H1, H14 (tools batch 5; filed: A38
  and A39). Brief: `plan/briefs/windows-pc-tools.md`, with the lead's message for batch 5.
- Branch `tools`, from f862c2b42; origin/main merged at ae65e9268. Written before the
  merge, with the final report, at the lead's request.
- The lead's notes: `tools/ci/run.py` and its tests are another worker's; E2 and B26 wait.

## 2. Process

- Running a new warning over the whole tree before writing its tests was right, and my
  reading of the result was wrong: I took 33 hits for false alarms because the entries
  were committed as killed. Compiling them showed that none builds. A claim about
  existing entries should be compiled first and explained second.
- For A35 the question was why, and the answer was not in the estimator: the Pi's branch
  still had the one from before A5. Four figures matched its fixed 30 s for each build to
  the second. `git log` on the reporting branch should be the first look at any report
  about a tool, before the code.
- Measuring the same entries here then showed the opposite defect in today's estimator
  (12 to 32 s for a run of 103 s), which the report would have hidden.

## 3. Inefficiency

- The measuring run cost 257 s for three numbers, and was worth it. Its report printed
  every recorded time, about 110 lines, of which I needed five.
- The mutation entries of A35 and H1 went through the new `--append-to` with a list: 23
  entries over three baselines in three calls, none retyped. Batch 4 did this by hand.

## 4. Rework

- F1 was committed (f2b0ac0c2) while `decisions.py check` failed on its own fixtures'
  numbers; I ran the check and the commit in one command, so nothing stopped it. Fixed in
  ec8557b84. The command should have joined them with `&&`.
- A35 was committed with three tests of `test_mutate_cli.py` failing: they quote the
  estimate's figures, and I had run `test_mutate_estimate.py` alone. The closing mutation
  run refused its baseline and `ci.sh deps` failed on them, which cost both runs (191 s
  and 173 s) a second time. The rule is in `vtr-worker.md` ("Before changing what a
  library outputs ... grep"); I did not grep the tests for `estimate`. Two of the three
  had also become load-dependent, and now match the high end by a pattern.
- F1's `reserve` first read the reservations twice, once in `taken` and once when it
  writes the ref. The surviving mutant showed that the first reading does nothing; it is
  gone.
- Changing `mutate/cli.py` and `spec.py` made five old entries stale, `estimate.py` two,
  `insn.py` and `collect.py` one each: requoted and rerun.

## 5. The work product

- `insn.py` takes the nested benchmarks off by measuring them apart. An exact-name option
  in `bench.hpp` would be simpler, but a base binary built from an old revision would not
  know it. Worth another look when every base has the option.
- The estimate for tests never timed is now honest and wide (15 s to 7 min). It narrows
  after one run. A test's size or its include count could narrow it sooner; not worth it.
- `decisions.py reserve` holds between the worktrees of one clone only. Two machines can
  still take one number; `renumber` is the answer to that.
- B4 is not built. Its design is in the final report.

## 6. Scripts and tools

- `insn.py x_bench` with a bare name in the working directory fails with a traceback
  (`./x_bench` works). Small; H6 is the item to do it with.
- `mutate.py --since REV` on `mutate_mutations.json` selects 354 of its entries (67 min to
  3.4 h), since its oracles share helpers. `--only branch` and `--match` on the changed
  file are what fits; `tests.md` says so.

## 7. Instructions

- `.claude/rules/tests.md`, "The spec": "`--append-to SPEC --why TEXT` writes one killed
  mutation into a spec". Now: "`--append-to SPEC` writes killed mutations into a spec: one
  given by `--from`, `--to` and `--why`, or a list, `--spec PROPOSED.json`, each with its
  own `why`". And one line more: "`--check-spec` prints `[WARNING]` for a `to` that leaves
  a name unused and for a `from` that moved to another function; it fails nothing. Read
  the warnings of the specs you changed."
- `.claude/skills/merge-worker/SKILL.md`, section 3, step 2: "renumber the branch's record
  (`git mv`, its heading, its row in `design/decisions/README.md`, every citation: `grep
  -rn ...`)". Now: "`tools/decisions.py renumber RECORD NEW --write`, then the bare
  numbers it lists, by hand".
- `.claude/agents/vtr-worker.md`, "Plan and records": "Number it as the brief reserves,
  else the next from `ls design/decisions` at commit". Now: "else `tools/decisions.py
  reserve`".
- `.claude/skills/measure/SKILL.md`, section 3: "`tools/perf/insn.py BENCH [--filter T]`"
  gains "`| --exact NAME`", and the block of `collect.py` commands a line with
  `--filter TEXT`.

## 8. Recommendations

- rule: the two `tests.md` lines above.
- skill: `merge-worker` and `measure`, as above.
- agent: `vtr-worker.md`, as above.
- code: A38 (36 entries that do not build) before A39's count of the rest.
- prompt: a report about a tool names the commit of the tool it ran.
