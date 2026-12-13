# Section extraction and transition review

Index: ids `RF-`. Subject: Section extraction and transitions in the audio model.

2026-12-11. Independent read-only review of the worktree after `37a2ae4`: all
`signal-filter` header/tests/benchmark/example/README, the frame/stream/crossfade
adapters and their tests. GCC's five section-kernel and 24 model cases pass.
No confirmed arithmetic/memory defect was found. Strict Jury residual handling
and two-sample DF2T history projection were checked under the documented IEEE
nearest/gradual-underflow assumptions. This report precedes contract corrections.

## RF-01: Equal-valued transition does not specify coefficient ownership

Contract/coverage hazard, not a confirmed violation of an existing promise.
`transition_to(new_span,N)` currently returns success without adopting the span
when its coefficients compare equal to the active ones. The caller cannot infer
whether the old table can be reclaimed from `transition_remaining()==0`.
Example: prepare an identical replacement table, submit it, then retire the old
plan. Current code keeps the old borrowed span. Choose/document the ownership
transfer and test coefficient addresses plus excited-state/audio preservation.

## RF-02: EOF may terminate before a fade and retain pending coefficient borrows

Contract/coverage hazard. A no-tail stream can become drained with an unfinished
fade. Both coefficient tables remain borrowed until reset/unbind under current
code. Reset cancels the pending target and retains the active/source configuration.
Define the terminal transition/disposal behavior, table lifetimes and reset target
explicitly, including a stream ending before the first/new final fade frame.
Tests should distinguish completed transition, unfinished transition and no-op.

## RF-03: Verification text still says transitions are untested

Documentation mismatch. The baseline report's final limitations list predates
the new optional cold-crossfade and state-projection comparison. Preserve the
historical baseline, but link current evidence and distinguish the remaining full
automation/runtime work from the specific transition policy now tested.

## Required follow-up and limits

Address RF-01 through RF-03 in the branch plan. No review result establishes
hardware fidelity or a general click-free control scheme. The cold-target-bank
comparison deliberately demonstrates a settling dip in one case; two-bank
crossfade rejects an overlapping transition explicitly rather than dropping it.
Independent release gates, additional profiles, numerical boundary/transition
failure tests, measured conditioning comparisons and mutations are still required
before completing the current goal.
