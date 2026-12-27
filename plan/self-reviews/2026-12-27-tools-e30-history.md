# Self-review: tests chosen by their history (E30)

- **Date:** 2026-12-27. **Plan item:** `plan/tools.md` E30. **Task:** a store of every
  ctest and mutation result, statistics, and `ci.sh sample LENGTH`; then the intent
  review's four starvation changes and two refinements.
- **Branch:** `worktree-agent-a63a02a0b9fd104ec`, 54ddb9522 (unmerged when written: the
  lead merges after the outer tier running on main).
- **The lead's notes:** the intent review says "serves", and both starvation conditions
  hold.

## Process

I built the whole tool before running it on the real tree; the scoring and the packer
were written against fixtures with costs I made up. The real sample came last, at the
lead's slot, and showed that the prices were 3.5 times too high (below). A dry run
(`sample 5m --dry-run`, 11.5 s, no build) and one real `check.py test` of a single cold
target in this worktree, run on the first day, would have shown the cold-price miss
without the build slot. That would have cost a minute.

The starvation round came from the intent review, not from my tests: my first scoring
test table had a "starvation" row, but it only checked that the jitter rotates ties, not
that a costly item gets its turn under churn. The rotation statistic then filled samples
in key order, so it could not show starvation. Had I written rotation as "the sampler on
a simulated clock" from the start, the starving expensive item would have shown up in
my own stats output.

## Inefficiency

- **The rotation's cost.** The first simulation took 0.15 to 0.29 s a sample over
  15,000 synthetic entries. Two rounds of profiling (lazy heaps, per-item floors in
  the packer) brought it to about 0.07 s. The real `stats --mutations` at 300 samples
  still took 47 s, fingerprints included. I set the cap at 300 rather than make the
  ranking incremental.
- **A stats run on old code.** I started `stats` in the background, changed the code
  under it, and had to kill the run and start again. Three real stats runs went this
  way.
- **The store version.** The new `seen` table first failed on the real store (version 1,
  no migration). I found that with a real run, not with a test; the upgrade test came
  after.
- **commit_checks' document trace.** The first commit of the round failed because
  RecordTest snapshotted the checkout and handed git its dirty `.md` files by name. The
  fault was mine from the first round. It passed then only because no `.md` file was
  dirty at those commits.

## Rework

- **Two mutants survived the rotation-matching case** (the `seen` insert, and the clock's
  step). Cause: the fixture started every item at the same moment and its longest wait
  came from the first sample, so neither the store's start times nor the clock's
  interval changed the answer. Lesson: a simulation test needs items whose start differs
  and a measured quantity that comes from a late sample.
- **A flag for a second pricing stage in run.py** survived its mutant. Outer has one such
  stage, so the flag was dead code. I removed it.
- **An Edit ending in a space** dropped the space in `note = '...` and made an existing
  entry stale. The worker file warns about exactly this.
- **`int()` before the ceiling division** in `sample_minutes` rounded 60.5 s down to
  1 minute. The table test caught it on its first run.

## The work product

- **(a) The cold-pricing miss.** The sample predicted 285 s and took 81 s.
  - With no `build/linux-gcc` tree, `pack.Builds` prices a configure at `CONFIGURE` =
    60 s and each target at `COLD_TARGET` = 60 s times the jobs.
  - In fact the configure took 5.7 s, and `aarch64_bench` (41 steps) came from ccache in
    2.2 s, against 180 s predicted for its test.
  - The defaults assumed a cold compiler cache. On this machine ccache is shared by every
    worktree, so "no tree" almost never means "nothing compiled".
  - Better, in order:
    - take the prices from another worktree's `.ninja_log` for the same commands (cost.py
      already reads one log; the rest is a lookup across `git worktree list`);
    - multiply cold prices by the ccache hit rate that `ccache -s` reports;
    - record each sample's predicted and actual seconds in the store, and scale the next
      prediction by their ratio.
  - The third is the cheapest and corrects every other price error as well. It is an
    open sub-item in E30.
  - The cost of the miss is a sample that uses a quarter of its budget, not an overrun.
- **(b) Reaching the whole corpus.**
  - Simulated: the real tree's entries are 15,693, 208 of them dearer than a 5-minute
    sample. 300 samples of 5 minutes (25 days at 12 a day) left 10,438 never run at their
    code, so they reached about 5,255, or 17.5 a sample.
  - At that pace, the 15,485 reachable entries take about 885 samples, 74 days at 12 a
    day.
  - The tests: 2,509, 14 beyond 5 minutes. 1,384 were still pending after 300 samples
    (3.75 a sample, at cold prices).
  - The same from the predictions: `stats` puts a full entry run at 51.7 h and a full
    test run at 29.0 h, at the 8 jobs. A 5-minute sample has about 275 s for work after
    the round and the stop. So the floor is 51.7 × 3600 / 275 ≈ 677 samples for the
    entries and 380 for the tests; with mixed packing the two together come to about
    1,060 samples, 88 days at 12 a day.
  - With the 81/285 ratio the real sample showed, these drop to about a quarter: about
    23 days at 12 a day for everything.
  - What would get there, by size:
    1. Correct the prices first (the factor of 3.5 above).
    2. A 20-minute nightly sample next to the 5-minute ones: one 20-minute sample does
       the work of five 5-minute ones (one round's 15 s instead of five).
    3. Batch an oracle's entries: a mutation entry pays its oracle's baseline per sample
       ("baseline ..." steps), and several entries of one oracle share it only when
       picked together. The ranking could favour entries whose oracle another pick has
       already paid for.
    4. For the statistic itself, an incremental ranking: only the picks' facts change
       between samples, apart from the clock and the jitter. With the jitter drawn once
       per item per rotation, each pending item's priority is linear in the clock
       (a + b·t), so the next sample's candidates come from those whose bound beats the
       current fill line. Then 885 samples would cost seconds, not the ~110 s that 0.12 s
       a sample gives.
  - Item 4 is worth doing only if the lead wires the sample into a tier and wants the
    coverage figure in every verdict. Items 1 and 2 are worth doing now.
- **Layout.** `history.py` is 550 lines of four commands. `stats` and `sample` would
  read better split out, the way `sampler.py` was split from `score.py`; not urgent.

## Scripts and tools

- **"What did this run record"** I asked with an inline Python query against the store,
  twice. A `history.py runs --since TIME [--source S]` printing counts per source, kind
  and outcome would replace it in one line.
- **The simulation benchmark** (a synthetic 15,000-entry rotation, timed) I ran three
  times from a scratch script. It belongs in `tools/tests/` as a cost-bounded case, or as
  `history.py stats --profile`.
- **The opened-documents trace** that commit_checks runs was the only way to see which
  test read a `.md`. A mode, `tools/ci/unit_tests.py --opened FILE`, that runs one test
  file and prints what it opened would have saved the hand-made loop over test classes.

## Instructions

- The brief's item 4 said "a sample never picks the same unchanged passing item twice
  while others at their current code have never run". Built literally, that is the
  starvation the intent review then found: an absolute exclusion with costs makes a dear
  item wait behind every cheap churn. A brief that orders a selection rule could ask for
  the rule's worst-case wait, not only the rule.
- The brief's budget lines ("under 50 ms per check.py test call, under 1 s per ctest
  stage") were clear and measurable. Nothing in it set a cost for `stats`, so I chose the
  rotation's cap myself.
- vtr-worker.md, "a script of several parts prints each part's count": the sample prints
  its picks per part only implicitly, in each pick line. A summary line per part (waited
  N, settled N, priority N) would have saved the `uniq -c` I ran on its output.

## Recommendations

- [code] Record predicted and actual seconds per sample; scale later predictions by the
  ratio (E30 sub-item).
- [code] Cold prices from other worktrees' `.ninja_log` before the 60 s defaults.
- [code] `sample` prints a count per part (waited, settled, priority) before the picks.
- [script] `history.py runs --since T [--source S]`: what the store recorded, counted.
- [prompt] A brief that states a selection rule asks for its worst-case wait under churn.
- [rule] A simulation's test has items with different start times and checks a quantity
  taken from a late step, not the first.
