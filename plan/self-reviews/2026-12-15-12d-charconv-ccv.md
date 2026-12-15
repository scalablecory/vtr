# Self-review: charconv review fixes CCV-1 to CCV-6 (2026-12-15)

- Task: fix the charconv adversarial review's findings CCV-1 to CCV-6, plus the
  `panics()` helper sub-item. Plan item: phase 12d, `charconv`.
- Branch: worktree-agent-a3e725ad7b50bb7ea (final work commit cf565e7d). Merge commit:
  eff786b1.
- The lead's merge notes: no conflicts and no fixes. plan, docs_check, indexes, deps
  and compliance all passed. One item filed: rerun `charconv_test`'s 29 older mutation
  entries.

## Process

The order was: apply the review's patch, then the fuzz header, then the oracle as a
ctest test, then the shared Python module, then the no-OS image, then stack and speed,
then the README and plan. That order worked. With hindsight I would change three things:

- **Start the benchmark first.** I started `collect.py` about 40 minutes in. By then
  the other workers had the load at 5 to 13, and it never got the lock in 20 minutes.
  The measure skill says to take numbers before the build-heavy part. Building
  `charconv_bench` and queueing it in the first five minutes would have been the better
  order. CCV-4's figure is the review's, labelled, and a sub-item stays open.
- **Name the probe after the component.** I kept the review's file name
  `exact_oracle_probe.cpp`. The gate's release step refused it (test-files:
  `tests/<component>_<topic>.cpp`), which cost a rename and a second partial gate. I knew
  the convention; I trusted the patch's names instead of checking them.
- **Check the generator on signed zero first.** I booted the QEMU image early (good:
  failures showed in seconds). Its first run failed on "-0": my generator dropped the
  sign, because a `Fraction` cannot hold a negative zero. A unit test of the module on
  signed zero, written before the generator, would have caught it on the host.

## Inefficiency

- **The lock wait:** about 20 minutes of wall time with the job queued, plus several
  `wait.py` cycles of 100 s each on a job that was never going to be granted at load
  10.
- **The oracle was slow at first:** 22 s on linux-gcc. Profiling showed `Fraction`
  arithmetic in `nearest_bits` dominating. Rewriting it in integers took it to 9.4 s.
  That was worth it, but I should have profiled before the first ctest run, not after.
- **`--since main` selected all 66 entries** (an estimated 70 minutes), because both
  oracle sources changed. I picked the format_test entries by hand with an inline
  Python filter. The 29 charconv_test entries were left unrun; that rerun is now
  filed.
- **Little build waiting:** ccache made builds take seconds. The gate's longest step
  was `deps`, at 80 s.

## Rework

- **The probe's name:** rename plus a rerun of the release step. Cause: copying the
  review patch's names without checking the test-files convention.
- **Mutant #60 was INVALID:** removing the only use of `sign` trips GCC's
  unused-parameter. Cause: I missed the rule in `tests.md` that a mutant must keep a
  parameter's use. I rewrote it as `(sign || s.size() > 1)`.
- **Mutant #55 survived on QEMU:** the subnormal boundary. Cause: the image's sample
  had no largest subnormals. I added `EDGE_BITS`. The mutation run did its job here.
- **"-0" read wrong in the first QEMU run:** a generator bug, fixed with
  `exact_double.text_bits`.
- **The console has no `%.*s`:** `platform::print` ignores precision, so I wrote a
  small helper that copies a view into a NUL-terminated buffer. Cause: I assumed
  printf parity without reading the console's formatter.
- **The README's case counts:** I counted from the generated `.inc` by line numbers
  and was off by one in two places. I corrected them from the image's own output line.
- **The plan's "untested" wording:** docs_check flagged the word "untested" inside a
  ticked item, because the review's finding text used it. I reworded the item.

## The work product

- **Where the image's cases come from.** `charconv_values_qemu` generates its cases at
  build time from Python. That makes every no-OS build depend on Python and on
  `tools/reference/`. A committed `.inc` would avoid that, but it can go stale, and the
  hook forbids writing generated files into the checkout from a script. I would keep
  the build-time generation.
- **Where the image lives.** The test is in the root `tests/freestanding/` rather than
  in charconv, because a library cannot depend on a platform. That follows the
  existing `clock_contract` pattern.
- **Splitting `exact_oracle.py`.** It mixes case generation with checking. It is fine
  at 160 lines.
- **The README's layout emulation.** `shortest()` in `charconv_cases.py` emulates
  `std::to_chars`' layout. I validated it on 22,000 doubles against the host probe, but
  nothing re-checks it automatically. A host test comparing it with `std::to_chars` on
  the same sample would pin it down. That is worth doing if the generator changes.
- **The stack figures.** They are sums of every frame in a file: an upper bound, not a
  call graph. A real `stack_usage.py` (already listed in plan/tools.md) would give the
  deepest chain.

## Scripts and tools

- **The stack measurement.** I ran a scratch script twice: it rebuilds a component's
  sources from `compile_commands.json` with `-fstack-usage` and sums the frames per
  entry point. This is the proposed `tools/size/stack_usage.py`:
  - Input: `PRESET COMPONENT`.
  - Output: one line per public function with its frame and its callees' frames.
  - It would have saved two ad-hoc runs and the manual summing.
- **Choosing entries by oracle.** `mutate.py --only` took indices that I computed
  with an inline Python filter on `test`. A `--test NAME` selector would do this in
  one flag.
- **A `--since` mode for changes that only add.** `--since main` cannot tell "an oracle
  only gained cases" from "an oracle changed". An option that skips entries whose
  oracle diff only adds `TEST_CASE`s would have cut 70 minutes to a few.
- **The lock queue's visibility.** `collect.py --wait 3600` queues silently. A queue
  position, or "N minutes above max-load so far", in `lock.py status` would have told
  me sooner to stop.

## Instructions

- The brief said "speed under the measure skill, labelled if loaded". The skill says
  that exit 75 means "try later, not measure anyway". Between those, a figure taken
  off the lock can only be quoted from someone else's probe. That is what I did, but
  the brief could say which to do when the lock never grants.
- The test-files naming rule is enforced only at gate time. A review's patch adds test
  sources with names the gate refuses. The adversarial-review skill could tell
  reviewers to name harness files `<component>_*`.

## Recommendations

- [script] `tools/size/stack_usage.py PRESET COMPONENT`: per-function frames plus
  their callees, for READMEs' stack claims.
- [script] `mutate.py --test NAME`, and a `--since` that ignores oracle diffs that only
  add cases.
- [skill] measure: queue `collect.py` at the start of a session, before any build, when
  the item needs numbers.
- [skill] adversarial-review: name harness and probe files `tests/<component>_*.cpp`,
  so a patch passes the release check unchanged.
- [rule] tests.md: before relying on a no-OS console in a freestanding test, check
  which printf features it supports (no `%.*s`).
- [code] A host test that checks `charconv_cases.py`'s layout emulation against
  `std::to_chars`.
