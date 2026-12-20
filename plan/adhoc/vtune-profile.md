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
- [ ] Failure-path fixture tests and mutation checks.
- [ ] Real project benchmark hardware-counter smoke run on this machine.
- [ ] Independent adversarial review, fixes and relevant repository checks.

## Decisions

- Use Linux perf driverless collection, VTune 2025.1 on this Haswell host; 2026.8
  rejects the CPU. Optional socperf module build fails but perf collection succeeds.
- Store the skill under `.claude/skills/` beside the project's existing skills and
  scripts under `tools/perf/`; share instructions with Codex through discovery links.
- Preserve raw reports and logs in ignored build output; emit bounded summaries.

## Changes to shared rules

Planned: skill inventory and tools index entries, a decision for VTune as a dev tool.

## Open questions

None. Merge and push remain the owner's decision.

## Log

- 2026-12-20: Created the ad-hoc worktree and plan. Verified installed VTune 2025.1
  can collect hardware hotspots using driverless perf on Haswell / Linux 7.0.
