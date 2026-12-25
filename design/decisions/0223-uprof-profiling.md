# 0223: uProf timer profiles for Windows builds, and their counters

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23);
  amended 2026-12-24 at the owner's request (items 1 and 5 to 7)
- Date: 2026-12-23
- Phase: 12j
- Governs: `tools/perf/uprof.py`, `tools/perf/win_counters.py`, `tools/perf/counters/`,
  `.claude/skills/profile-uprof/`

## Context
The owner asked on 2026-12-23 that uProf support join the repository beside the VTune
skill. The PC has an AMD processor, Windows, WSL2 and uProf 6.0.1520. The project uProf
came from samples through an elevated service, which vtr was not to use.

On 2026-12-24 the owner asked that the skill be made to work, and wondered whether the
elevated scripts used for Hyper-V were a way. They are, but not for uProf itself.

## Alternatives
- **uProf, elevated.** Tried on 2026-12-24: it refuses counters with the same words. Its
  library asks Windows whether the feature `VirtualMachinePlatform` is on, and WSL2 needs
  that feature. Rights do not enter into it.
- **Making uProf's check answer otherwise** (a patched library): it would put AMD's kernel
  driver to work in a setting that AMD excludes, and a fault there stops the machine.
- **Counter samples by Windows' tracing**, which would give counters by function. The
  kernel took the sources and showed them as in use, and no sample came: not for cycles,
  instructions or its own timer, nor through `wpr.exe`. That fits an overflow interrupt
  that does not reach Windows under its hypervisor on this processor. That reason is a
  guess; the missing samples are not.
- **Turning WSL2 off** for counters: it stops the machine's other work, and is the
  owner's to decide.
- **Linux perf events in WSL2**: they count there, and suit Linux builds. They cannot
  profile a Windows program.

## Decision
- **1. Timer samples from uProf, counters from Windows.** The tool uses uProf's timer
  configuration, as the normal user. With `--counters` it runs the program once more while
  Windows' kernel tracing notes the counters at each thread switch, and adds up the
  differences over the program's threads.
- **2. Optional.** uProf is a development tool that the owner installs, and so is the
  counter runner. No build, test or check needs either.
- **3. The same discipline as VTune** (decision 0118): fixed work, a warmup, the machine
  lock, saved provenance, bounded output. The two tools share the code for that.
- **4. A profile must show the program.** uProf exits 0 when the program fails, so a
  profile with no samples of it, or no named function of it, is a failure.
- **5. Only the recording is elevated.** It is one installed script behind one scheduled
  task, as for Hyper-V. It takes a program's file name, a time and up to six counters, and
  starts nothing. The trace covers the machine, so only administrators can read it, it is
  deleted, and only the counts of the program named come out.
- **6. Wrong counts are a failure.** The runner refuses a trace with a lost event, a full
  file, or a thread switch that does not follow from the one before it on its processor.
- **7. AMD's events by name, in the registry** (the owner asked for it, 2026-12-24).
  `zen3.wprp` defines them and Windows' `wpr.exe` enters them, since Microsoft documents
  that format for AMD and not the registry's. `register.ps1` then compares what Windows
  kept with what was asked, because it cuts a code above 0xFF to eight bits silently.
  `uprof.py` compares them again before each run, and counts named sets (`--counters
  core`), so that the choice of counters and their ratios are not left to the reader.

## Consequences
Windows builds can be profiled by function on this machine, and counted as a whole. A
counter by function still needs a Linux build. Any program of the installing user can ask
for the counts of any program by its name. Revisit if uProf allows counters beside WSL2, or
if Windows delivers samples.

## Evidence
On 2026-12-23, without elevation: `collect --config tbp` and `report` succeeded on
`random_bench.exe` from the `windows-clang` preset, with function names. `assess` and
`cpi` failed with "Only timer-based profiling (TBP) is available when WSL2 is enabled".
`perf_event_open` in WSL2 counted cycles, instructions, branches, branch misses and ops.
AMD's guide (document 57368) says nothing about rights on Windows, or about WSL.

On 2026-12-24, elevated: uProf's `cpi` and `assess` failed with the same message. Seven
ways of asking for samples gave none, and counting at thread switches gave 40,563 records
in one short run, none lost and none out of order. Through the installed runner,
`siphash24` of the Windows build took 193.2 instructions an operation in both of two runs
on a busy machine; callgrind gave 193.1 for the Linux build. `generator below` took 169.3,
and 168.1 there.
