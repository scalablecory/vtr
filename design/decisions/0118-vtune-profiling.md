# 0118: VTune as an optional host development profiler

- Status: auto-accepted (implemented 2026-12-20, before the owner could accept it)
- Date: 2026-12-20
- Phase: ad-hoc vtune-profile
- Governs: `tools/`, `.claude/skills/profile-vtune/`

## Context

The owner requested repeatable, agent-friendly VTune profiling. The development
Haswell machine runs Linux Mint 22.3 / kernel 7.0. VTune 2026.8 rejects its CPU;
2025.1 successfully collects hardware hotspots through Linux Perf, despite failure
to build the optional socperf driver. Existing timing tools already share a machine
measurement lock.

## Decision

1. Use Intel VTune as an optional development tool, never a runtime dependency or CI
   requirement. Prefer the verified 2025.1 executable on this host with an explicit
   override for other machines. Counter support is established by collection.
2. Collect hardware hotspots with stacks using driverless Linux Perf. Installation,
   permissions and kernel changes remain outside the profiling scripts. Reuse the
   machine lock, pin the workload, fix benchmark iteration counts and retain full
   provenance and logs. Preserve inherited environment but explicitly fix and record
   common locale/thread/seed controls and allow declared overrides.
3. Limit console output and subprocess lifetime; retain raw data for targeted queries.
   Fixed work does not make sampled events deterministic. No sampling result alone
   establishes an unprofiled speed claim.

## Alternatives

Linux perf alone is useful for counter checks but lacks VTune's report workflow.
Callgrind remains the project's instruction-count tool; it measures a different model
and cannot replace native hardware hotspot attribution. Intel kernel modules add a
kernel-version dependency and are unnecessary for the verified collection path.

## Consequences

VTune is separately installed proprietary tooling. Hardware event availability and
source attribution depend on the host and symbols. Results consume disk under ignored
build output. Profiles are repeatable experiments with recorded conditions, rather
than exact replay or performance gates.
