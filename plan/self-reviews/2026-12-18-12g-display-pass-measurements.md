# Display paint-pass measurements self-review

Date: 2026-12-18. Task: phase 12g, display sink, TG-1's remaining quiet-machine
pass measurements. Branch: `codex/m5-display-pass-measurements`. Measured evidence:
`1284bdf1`; final worker integration: `f817c804`. Lead merge: `fec7d9ea`, with no
benchmark corrections; generated counts reconciled in `0e09842a`. Post-merge deps
passed in 92 s. The outer tier remained pending, so no outer pass or milestone
completion is claimed. Main was merged before this review.

## Process

The ordinary benchmark harness times whole loops and reports ns/op medians. That
could not supply the requested maximum observed single paint pass. A separate
source and explicit mode in the existing binary kept individual clock intervals
separate from loop setup, allocation, dirtying and output. The ordinary benchmark
path stayed unchanged. A quick mode checks one scroll repaint at every size;
completion, pass-count bounds and the return's agreement with dirty state are
checked in the sampled path itself.

Clang's first named-target build took 22.5 s. GCC configured in 10.1 s and built in
10.3 s. The new smoke took 0.5 s on each compiler; the existing smoke took 9.4 s
on GCC and 5.2 s on Clang. Source and size lint, formatting, docs and plan checks
passed. The resumed final deps run passed in 91 s.

## Inefficiency

The first complete deps run took 250 s, including 160.581 s for 1148 tool tests,
while the lead's outer tier was active. Repeating broad checks consumed much more
time than building this benchmark. Those are observed times, not evidence that
the dependency suite can be removed from the merge process.

The worker waited for the lead's outer tier before sampling. The user paused
execution during final checks; the running deps session was interrupted and exited
130. On explicit resumption it was rerun, rather than treating an interrupted
check as a pass. No new measurements or source changes were needed on resumption.

The measurement request itself waited for permission before execution. The actual
command completed in about 0.22 s at load 0.24, with the lock released at that same
load. Permission and scheduling waits are not benchmark execution time. Sending
the completion message immediately let the lead resume its fixture builds before
the README and final checks were finished.

## Rework

An attempted main merge refused because the measured plan edits were uncommitted.
Committing them first made the next merge straightforward. Its generated PLAN
conflict was resolved with `tools/plan.py resolve`; the lead's GIF investigation
and memory-fixture findings survived alongside the display tick. No production
or benchmark behavior had to be corrected after the initial builds.

## The work product

The evidence is explicitly a maximum observed over twenty scroll repaints per
size, with one initial paint sampled separately. Ordinary write-back RAM, clock
overhead and preemption limit what those figures mean. They establish neither a
hard time bound nor the cost of a hardware framebuffer or QEMU stores. Keeping
those limitations beside the table prevents an observed maximum from becoming a
latency guarantee.

Reusing the harness's metadata printer also prints its normal ns/op median header.
The custom rows and README explain that these are individual-pass maxima, but the
header remains awkward. A small future improvement could separate machine
metadata from statistic-description printing. It is not necessary to change the
generic harness merely for this task, and no such change was made.

## Scripts and tools

The existing benchmark binary, lock, plan resolver and test runner were sufficient.
No new generic tool was needed. The lead's post-merge mutation estimate selected
115 entries, including 113 image oracles, for approximately five hours because of
broad changed-oracle/CMake tracking. The lead did not run that sweep for this
benchmark and test-only merge; runtime code was unchanged and the separate memory
repair's two relevant mutation proofs passed. That estimate is a selection result,
not a measured runtime for this worker's task.

## Instructions

The brief's instruction to distinguish maxima from aggregate averages prevented
misusing the standard ns/op output. Its explicit quiet-window handshake also
prevented collecting loaded-machine absolute figures while outer builds ran.
The user pause took precedence over the instruction to finish final checks.
No project instruction needs correction to describe those decisions.

## Recommendations

- **prompt:** When a benchmark mode reports custom statistics, inspect its shared
  output header too; describe which fields apply, rather than silently inheriting
  an aggregate-median label.
- **prompt:** Separate approval or quiet-window waiting from command execution time
  in reports, and send measurement completion before unrelated documentation work.
- **agent:** Commit completed local plan edits before merging main, then regenerate
  the summary after merging; a refused merge is avoidable rework.
