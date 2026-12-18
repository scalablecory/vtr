# Self-review: the buffer ring's growth

- Date: 2026-12-18. Task: phase 11b, "The prototype", third item: `buffer_ring` growth,
  then the http server native on the contract.
- Branch: `worktree-agent-a5660827b24de3ecd`, final commit 400b33d2; merged by the lead on
  main. Merge notes: none beyond the merge; `PLAN.md` left to the lead (auto mode refused
  `tools/plan.py write` again).

## Process

- Reading the kernel's interface first decided the design: a pbuf ring's slots need not
  hold buffers, so growth within one group replaced the brief's "second group". That took
  minutes and saved building group switching.
- I listed the mutants (top-up, give-back, waiter check, grow on ENOBUFS, id reuse, cap,
  block boundary, dry pool, destructor return) before writing the four test cases, so
  each case was shaped to kill specific ones; 14 of 15 were killed on the first run.
- I judged the native server too big only after reading `server_head.hpp`'s read paths.
  Reading them at the start (ten minutes) would have let the plan sub-item and report be
  drafted alongside the growth instead of at the end.

## Inefficiency

- The first full gates stopped at deps on the stale `PLAN.md` (known from the last
  self-review) and had to be rerun with `--only` minus deps: about 4 minutes lost to the
  http standalone build. I should have run `--only` minus deps from the start.
- `git worktree add` into the scratchpad failed: a `base` directory from an older session
  sat there. A task-named subdirectory (as the agent file says) fixed it.
- The benchmark binary's path (`build/linux-clang/vtr/http/`, not the source layout)
  needed a `find`.

## Rework

- One `-Wconversion` error on gcc (uint32 id into a uint16 free list): I built on gcc
  first, so it cost one build.
- Three existing test configs needed `.spare` because `valid()` now refuses
  `spare > entries`, and a refusal case's pool count changed. Expected, but I found them
  by reasoning, not by a grep for `buffer_ring_config` users; a grep would be faster.
- The idle report's first wording ("holds 3 of 4096 bytes") was wrong and was fixed
  before commit.

## The work product

- The growth policy (spare, twice spare) is a fixed hysteresis. A load with bursts larger
  than `spare` still takes one ENOBUFS round trip per buffer past it. A per-burst
  batch (grow by the burst seen) could remove that; not worth it before the native server
  shows whether it matters.
- +23 instructions a request on the exchange path, from the top-up branch and counts in
  `take()`. Small; the counts could go behind a stats policy if the native server needs
  the margin.
- The native server remains the main gap; the reader's one-buffer window is its first
  blocker.

## Scripts and tools

- `check.py gate NAME --skip deps` (or deps failing only on `PLAN.md` reported without
  stopping) would have saved the gate rerun; the last self-review asked for it too.
- A `check.py bin TARGET -p PRESET` that prints a built target's path would replace the
  `find`.
- `insn.py --base` needed a base binary built by hand in a scratch worktree; a
  `--base-rev REV` that builds it (as `footprint.py diff --base` does) would save the
  worktree steps.

## Instructions

- The brief said "If the harness refuses `tools/plan.py write`, say so": that worked.
  But the gates' deps step still fails on every worker branch that ticks; the rule
  could say to run gates with `--only` minus deps in that case.

## Recommendations

- script (`check.py gate`): skip or soften deps when its only failure is `PLAN.md`.
- script (`insn.py`): `--base-rev REV`, building the base itself.
- script (`check.py`): print a target's binary path.
- prompt: a brief that offers a fallback ("if too big, leave the server") should ask the
  worker to size that part before starting the first.
