# 0223: uProf timer profiles for Windows builds

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 12j
- Governs: `tools/perf/uprof.py`, `.claude/skills/profile-uprof/`

## Context
The owner asked on 2026-12-23 that uProf support join the repository beside the VTune
skill. The PC has an AMD processor, Windows, WSL2 and uProf 6.0.1520. The project uProf
came from samples through an elevated service, which vtr was not to use.

## Alternatives
- **An elevated helper** (a fixed script and one scheduled task, as for Hyper-V). It was
  designed, then dropped: it would add a privileged path on the owner's machine. uProf's
  message ties the refusal of counters to WSL2, not to rights, so it might gain nothing.
  Elevated collection was not tried.
- **Turning WSL2 off** for counters: it stops the machine's other work, and is the
  owner's to decide.
- **Linux perf events in WSL2**: they count there, and suit Linux builds. They cannot
  profile a Windows program.

## Decision
- **1. Timer samples only.** The tool uses uProf's timer configuration, as the normal
  user, and claims no counter. It never elevates and changes no setting.
- **2. Optional.** uProf is a development tool that the owner installs. No build, test or
  check needs it.
- **3. The same discipline as VTune** (decision 0118): fixed work, a warmup, the machine
  lock, saved provenance, bounded output. The two tools share the code for that.
- **4. A profile must show the program.** uProf exits 0 when the program fails, so a
  profile with no samples of it, or no named function of it, is a failure.

## Consequences
Windows builds can be profiled by function on this machine. Instructions, misses and
branches still come from Linux builds. Revisit if uProf allows counters beside WSL2, or
if a Windows-only problem needs them.

## Evidence
On 2026-12-23, without elevation: `collect --config tbp` and `report` succeeded on
`random_bench.exe` from the `windows-clang` preset, with function names. `assess` and
`cpi` failed with "Only timer-based profiling (TBP) is available when WSL2 is enabled".
`perf_event_open` in WSL2 counted cycles, instructions, branches, branch misses and ops.
AMD's guide (document 57368) says nothing about rights on Windows, or about WSL.
