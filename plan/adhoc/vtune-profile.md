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

- [ ] Skill and third-party-tool decision; compact preflight, collection and reports.
- [x] Failure-path fixture tests and mutation checks: 15 fixture cases pass; all 10
      mutants killed by tools/tests/test_vtune.py.
- [x] Real project benchmark hardware-counter smoke run on this machine:
      build/vtune/text-grid-smoke; hardware Perf with stack collection enabled,
      positive counters and paint_row attribution. Final report validators pass.
- [ ] Independent adversarial review, fixes and relevant repository checks.
- [x] Fix VTP-01: reject nonfinite summary metrics; regression reproduced before
      fix, now passes and finite-check mutation is killed.
- [x] Fix VTP-02: terminate collector groups on SIGTERM; regression reproduced
      before fix, now passes and handler-removal mutation is killed.
- [x] Fix VTP-03: descendant timeout/SIGTERM cases prove group cleanup; parent-only
      termination mutation is killed. Independent reviewer verified all fixes.

## Decisions

- Use Linux perf driverless collection, VTune 2025.1 on this Haswell host; 2026.8
  rejects the CPU. Optional socperf module build fails but perf collection succeeds.
- Store the skill under `.claude/skills/` beside the project's existing skills and
  scripts under `tools/perf/`; share instructions with Codex through discovery links.
- Preserve raw reports and logs in ignored build output; emit bounded summaries.

## Changes to shared rules

Added skill inventory and tools index entries, decision 0118 for optional VTune use,
and a Codex discovery link to the same skill under `.agents/skills/`.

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
