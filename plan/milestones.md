# Milestone definitions

## The milestones from M6 on (2026-12-28)

`PLAN.md`'s milestone table has the order, each one's "reached when" and its phases. The
order comes from the owner's request of 2026-12-28 (`plan/briefs/benchmarking-round.md`):
M6 is the performance loop, and M7 and beyond prioritize the Raspberry Pi 3B, KVM and
Hyper-V. The rest was arranged by the lead (Claude), after a reviewer's verdict:

- **M7 needs no board.** The owner, 2026-12-28, on the draft's "M7: Raspberry Pi 3B ...
  first, then on a real board": "the real board will need to wait; I need to make sure you
  don't block the project on M7 not being complete. real hardware should be moved to a
  later milestone." Claude's reading: M7 is reached on QEMU and register models alone;
  every real board is in M14; no milestone before that needs a board, an account or an act
  of the owner. What waits for the owner is one list in `PLAN.md`, and an unanswered line
  leaves a row "not measured".
- **M8b, clusters,** is the owner's request of 2026-12-28 (their words are in
  [phase 29](phase-29-clusters.md)): "This comes after M8". Claude's reading: directly
  after it, before the framework; the letter keeps the later numbers as they are.
- **M10, the foundations, comes before the guides (M11),** so that no guide is written for
  error handling that then changes, and before any hardware, as the owner wanted it on
  2026-12-13 (the heap, exceptions, the transactional store).
- **M13 orders the other boards' drivers by their own worth,** not by a board's day.
- **M14 starts with the Pi 3B.** Its phases write no new drivers (the owner, 2026-12-13).
- Known costs that no trace of M6 asks for wait for M10's second loop.

These orders of the owner gave way to the request of 2026-12-28: one milestone for each
board with x86-64 first, Hyper-V after all Pi drivers, and M6 as every known cost of
hello-web (2026-12-17); the framework right after M5, before M6 (2026-12-23); the security
diagnostics in M6 (2026-12-19), now in M9. Text written before that day uses the old
numbers: [plan/done/](done/README.md#the-milestones-old-numbers) has both.

## M1 definition

In [plan/done/milestones.md](done/milestones.md).

## The milestones after M4 (the owner, 2026-12-17)

In [plan/done/milestones.md](done/milestones.md).

## M5 definition (replaced 2026-12-17)

In [plan/done/milestones.md](done/milestones.md).

## M6 definition (replaced 2026-12-17)

In [plan/done/milestones.md](done/milestones.md).

## M7 definition (replaced 2026-12-17)

In [plan/done/milestones.md](done/milestones.md).

## M4 definition

In [plan/done/milestones.md](done/milestones.md).

## M3 definition

In [plan/done/milestones.md](done/milestones.md).

## M2 definition

In [plan/done/milestones.md](done/milestones.md).

## M1c definition

In [plan/done/milestones.md](done/milestones.md).

## M1b definition

In [plan/done/milestones.md](done/milestones.md).
