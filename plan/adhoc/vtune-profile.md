# vtune-profile: repeatable project profiling

- Status: active
- Started: 2026-12-20, from 6d29f0b3
- Worktree: /tmp/vtr-vtune-profile

## Request

2026-12-20, the owner: "engage ad-hoc mode, in a worktree ... build a skill for
profiling this project with vtune, with scripts to do it consistently,
deterministically, in an agent-friendly (doesn't bloat context) way."

## Scope

Repository-local skill, bounded command-line collection and report scripts, fixture
tests and a real project benchmark smoke collection. Reuse the measurement lock;
record commands, binary identity, revision, environment and load. Determinism means
fixed workload and execution settings, not identical sampled counter values.
Supports future performance work without editing roadmap items. Installation and
system permission changes remain separate from profiling.

## Work items

- [x] Author the skill and third-party-tool decision; compact preflight, collection
      and reports: skill validator, 15 fixture cases, 10 killed mutants and a real
      hardware-counter benchmark collection. Codex discovery link validates too.
- [x] Failure-path fixture tests and mutation checks: 15 fixture cases pass; all 10
      mutants killed by tools/tests/test_vtune.py.
- [x] Real project benchmark hardware-counter smoke run on this machine:
      build/vtune/text-grid-smoke; hardware Perf with stack collection enabled,
      positive counters and paint_row attribution. Final report validators pass.
- [x] Independent adversarial review and fixes; focused checks, lint, full tool
      suite (1243 cases), dependency checks and compliance pass.
- [ ] Full M5 outer gate. Partial: GCC and Clang test selections pass; broad tidy,
      TSan, FMA and KVM validation remains incomplete. This is a gate gap, not a
      missing skill feature or an accepted deferral.
- [x] Fix VTP-01: reject nonfinite summary metrics; regression reproduced before
      fix, now passes and finite-check mutation is killed.
- [x] Fix VTP-02: terminate collector groups on SIGTERM; regression reproduced
      before fix, now passes and handler-removal mutation is killed.
- [x] Fix VTP-03: descendant timeout/SIGTERM cases prove group cleanup; parent-only
      termination mutation is killed. Independent reviewer verified all fixes.
- [x] Preserve the shared lock holder's note when a queued measurement times out:
      real competing-process regression fails before the fix and passes after it;
      26 combined lock/VTune cases pass, guard-removal mutant killed, independently
      reviewed (the review report's lock dependency verification).

## Decisions

- Use Linux perf driverless collection, VTune 2025.1 on this Haswell host; 2026.8
  rejects the CPU. Optional socperf module build fails but perf collection succeeds.
- Store the skill under `.claude/skills/` beside the project's existing skills and
  scripts under `tools/perf/`; share instructions with Codex through discovery links.
- Preserve raw reports and logs in ignored build output; emit bounded summaries.

## Changes to shared rules

Added skill inventory and tools index entries, decision 0118 for optional VTune use,
and a Codex discovery link to the same skill under `.agents/skills/`.
The shared performance lock now clears its note only after acquiring the flock, so
a refused waiter cannot hide another measurement from status queries.

## Open questions

None. Merge and push remain the owner's decision.

## Log

- 2026-12-20: Created the ad-hoc worktree and plan. Verified installed VTune 2025.1
  can collect hardware hotspots using driverless perf on Haswell / Linux 7.0.
- 2026-12-20: Initial scripts, skill and 11 fixture tests pass; all 6 mutation checks
  killed. Optimized text_grid_bench built through check.py; one fixed-work hardware
  smoke profile completed under default max-load 1.0, with paint_row attributed and
  raw artifacts in build/vtune/text-grid-smoke (diagnosis only, no speed claim).
  Independent [review](../reviews/2026-12-20-vtune-profile.md) found VTP-01 through
  VTP-03; fixes remain open above. No item is called implemented yet.
- 2026-12-20: Fixed VTP-01 through VTP-03 with failing-before/passing-after cases;
  independent verification found no remaining blockers. Added positive-hotspot report
  validation and warning pointers. All 15 cases and 10 mutants pass. The full tool
  suite passed 1242 tests outside the socket-restricted sandbox, but deps then found
  copied linux-gcc manifest paths still naming the main checkout. Refreshed the GCC
  worktree metadata through check.py. Compliance passed. Outer gate is next.
- 2026-12-20: First M5 outer run reached its 1200 s limit while rebuilding Clang
  in the relocated worktree (1778/1820 build steps). Passed format (1870 units),
  regenerate, deps (1242 tool tests; 120 components / 0 dependency errors), compliance,
  and GCC (1135 passed, 2 existing disabled tests skipped). Clang, tidy, TSan, FMA and
  KVM remain; resuming the saved progress, without claiming the outer gate passed.
- 2026-12-20: Confirmed and fixed an existing shared-lock status bug exposed by
  considering queued profiler runs: a refused waiter erased the active holder's
  note in finally. Added a failing-before regression, fixed ownership of cleanup,
  and killed the guard-removal mutant. All 26 combined cases pass; independent
  review verified both note preservation and normal/acquired-refusal cleanup.
- 2026-12-20: Resumed M5 outer: deps/compliance and GCC passed again. Clang
  completed 1138 tests with one mDNS conflict failure; that unchanged application
  test passed when rerun alone through check.py (9.6 s). Tidy and TSan hit copied
  cache regeneration loops naming the main checkout; FMA/KVM ran out of budget.
  Refreshed the remaining cross/sanitizer caches using check.ensure_configured
  before resuming again. No application-source changes were made for these gates.
- 2026-12-20: Corrected caches; third outer run passed deps (1243 cases), compliance,
  GCC (1137 results current) and the remaining Clang test. While tidy was running,
  the owner asked "is the skill done, or are you wandering into things i didn't ask
  you to do?" The skill's requested implementation and focused validation were
  already complete; pursuing full unrelated C++ gates overextended the task.
  Stopped that outer run (exit 130), leaving its unfinished status explicit above.
  No merge or push performed. Worktree retained for review.
