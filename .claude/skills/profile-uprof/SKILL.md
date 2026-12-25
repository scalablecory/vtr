---
name: profile-uprof
description: Profile vtr's Windows builds from WSL - which functions a windows-clang program spends its time in (AMD uProf timer samples), and its hardware counters (cycles, instructions, IPC, branch and cache misses, by Windows' own tracing) - with fixed benchmark work and saved reports. Use to find CPU hotspots of a Windows build, or to count its instructions and misses, on an AMD machine with WSL2 on.
---

# Profile with uProf

Use `python3 tools/perf/uprof.py`, from WSL, as the normal user. It says where a Windows
program spends its time, by function, and with `--counters` what the processor counted for
the whole program. For a Linux program use `profile-vtune` or `insn.py`; for a speed claim
use `measure`.

**What works on the PC** (uProf 6.0.1520, Windows 11 build 26300, Ryzen 9 5950X, checked
2026-12-24):

| Wanted | Result |
|---|---|
| Time by function (timer samples, 1 ms) | Works, without elevation |
| Counters of a whole program | `--counters`: works, through the installed runner, without a prompt |
| Counters by function | None. Windows delivered no counter samples, elevated, by its API or by `wpr.exe` |
| uProf's own counters (`assess`, `cpi`) | Refused, elevated too: it looks whether the Windows feature `VirtualMachinePlatform`, which WSL2 needs, is on |

Do not turn WSL2 off, change boot settings, or patch uProf to get more: those are the
owner's to decide. "What the hypervisor takes away", below, has the reasons and the ways
round.

1. Run `doctor`. It says whether the counter runner is installed. Never run an
   `AMDuProfCLI.exe` subcommand with `-h` from WSL: it waits for a key. Its help is in the
   `Help\text` folder beside the program.
2. Build the target with `tools/check.py build -p windows-clang TARGET`. That preset is
   optimized and writes the PDB that gives functions their names.
3. Choose an iteration count that runs for several seconds, then profile exactly one
   benchmark:

   ```sh
   python3 tools/perf/uprof.py bench siphash-base --cpu 6 --counters \
     --binary build/windows-clang/vtr/random/random_bench.exe \
     --filter siphash24 --iterations 200000000
   ```

   The default is one warmup and three collections, 120 s for each step and 30 s of
   waiting for a quiet machine. A report takes about 9 s beside its collection. The tool
   takes the machine lock itself, so never wrap it in `lock.py run`; 75 means refused,
   try later. The lock sees WSL's load only, not what Windows runs. No argument of the
   program may have a space: uProf would split it.
4. For another program use `run LABEL --cpu N -- PROGRAM.exe ARG...`. It must end by
   itself. uProf exits 0 even when the program fails, so for `run` read
   `collection.stdout`; `bench` checks its result line. `--input FILE` copies a file
   beside the program, whose working directory is that folder. `--env KEY=VALUE` passes
   a variable. Both are saved, so put no secret there. A DLL of your own needs `--input`.
5. Read the summary, or `show build/uprof/LABEL --top 10`. Do not print `report.csv`.

`build/uprof/LABEL/` holds `manifest.json` (commands, status, revision, hashes),
`source.patch`, `load.json`, and for each run the raw session, `report.csv`,
`hotspots.csv`, `counters.json` and the logs. The program runs from a copy under
`%LOCALAPPDATA%\vtr-uprof`, which is removed. After a failure the tool also stops that
copy, because Windows keeps it running when uProf is killed from WSL. If the tool itself
is killed with SIGKILL, look for the program in Task Manager.

A function with few samples is noise: at 1 ms, 0.01 s is ten of them. Inlined code counts
for the function that holds it. A name such as `ntdll.dll!0x18003c579` has no symbols.

## Counters

Each run with `--counters` starts the program once more, without uProf, and prints its
counts, those of one iteration (`/op`) and their ratios.

- The counts are of the program's own threads, from its start to its end: start-up is in
  them, so give it seconds of work. Interrupts taken on its threads are in them too.
- A program that it starts is not counted. `run` pins the timer collection to `--cpu`,
  and not the counted run.
- The instruction count can be compared between busy moments; cycles and misses cannot.
  On `random_bench`'s `siphash24` it gave 193.2 an operation twice, and callgrind 193.1
  for the Linux build.
- `--counter NAME`, up to six times, counts others: `wpr.exe -pmcsources` lists the names.
  They are Windows' names, and which event of the processor each one is, is not
  documented: `DcacheMisses` need not be what a uProf or `perf` table calls that.
- To find which function misses, count two benchmarks that differ in it, or sample the
  Linux build (below).

## What the hypervisor takes away

The program profiled is an ordinary Windows process on the host, not in WSL2 and not in a
VM. It is limited all the same: with WSL2 or Hyper-V on, the hypervisor starts below
Windows, which is then its root partition. `wsl --shutdown` changes nothing, since the
hypervisor stays until a restart without it.

| Of the processor (Zen 3) | Windows host | WSL2 (Linux builds) |
|---|---|---|
| Core counters, whole program | `--counters`: Windows' generic names | Any AMD event by its code, through `perf_event_open` |
| Core counter samples, so counts by function | None came | Work: 1684 samples of 1.68e9 instructions at one per million |
| IBS: samples of single instructions, with load latency and the cache that answered | uProf lists "No" | No `ibs` device |
| L3 and data fabric counters | uProf lists "No" | Not tried |

Ways to more, the cheapest first:

1. **Count or sample the Linux build in WSL2.** A raw event (type 4) has the event in bits
   0 to 7 and its unit mask in bits 8 to 15: `0x4843` is PMCx043, fills of the data cache,
   from memory only. PMCx076, 0C0, 0C3, 029 and 043 counted there on 2026-12-24. No tool of
   the tree does this yet, and code that only Windows runs is out of its reach.
2. **Give Windows AMD's own events for `--counters`.** Microsoft documents extra counters
   under a key for each processor model in the registry ("Recording Hardware Performance
   (PMU) Events", Windows Performance Toolkit). Not tried here; it changes the machine's
   registry, so ask the owner. It would name events exactly, and still not give functions.
3. **WSL2 and Hyper-V off for a session,** which the owner decides: a restart each way, and
   no WSL or VM meanwhile. It should bring all of it back. uProf looks at the feature
   `VirtualMachinePlatform` and not at the hypervisor, so stopping only the hypervisor at
   boot may not satisfy it. Not tried.
4. **Linux started on the bare machine,** for Linux builds: `perf` with IBS. Not tried.

## The runner

`tools/perf/counters/runner.ps1` runs elevated, as the scheduled task
`\vtr\counters-runner`. It starts no program: it records every thread switch of the machine
with the counters, for at most 600 s, while `uprof.py` runs the workload unelevated. The
trace stays in a folder that only administrators can read and is deleted; the counts of the
one program named come out. So any program of that user can learn the counts of any
program's threads, by its file name. That is all that installing it gives away.

Installing it needs the owner at the PC, for one administrator prompt: ask first. Read both
scripts, put copies in a folder on a Windows drive, and take the `sha256sum` of the runner.
Then, elevated:

```powershell
powershell -ExecutionPolicy Bypass -File install.ps1 -User DOMAIN\name `
  -Inbox C:\Users\name\AppData\Local\vtr-counters\inbox -Sha256 HASH
```

The same with `-Remove` takes it away. A changed `runner.ps1` works only once it is
installed anew, after `-Remove`. The one installed is the copy here (2026-12-24): its
sha256 begins 767e2f89.
