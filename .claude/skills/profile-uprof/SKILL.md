---
name: profile-uprof
description: Profile vtr's Windows builds from WSL - which functions a windows-clang program spends its time in (AMD uProf timer samples), and its hardware counters (cycles, instructions, IPC, branch, cache and TLB misses, by Windows' own tracing) - with fixed benchmark work and saved reports. Use to find CPU hotspots of a Windows build, or to count its instructions and misses, on an AMD machine with WSL2 on.
---

# Profile with uProf

`python3 tools/perf/uprof.py`, from WSL, as the normal user. For a Linux program use
`profile-vtune` or `insn.py`; for a speed claim use `measure`.

| Question | Option | Read |
|---|---|---|
| Which functions take the time? | none | the functions, longest first |
| Is it slow by instructions, branches or the cache? | `--counters core` | the ratios, and misses per 1000 instructions |
| Does it wait for memory, or for the TLB? | `--counters memory` | `AMD_DEMAND_FILLS_DRAM`, `AMD_DTLB_WALKS` |
| Which cache do its lines come from? | `--counters fills` | the four sources of `AMD_DC_FILLS` |
| One event of my own | `--counter NAME`, up to six | [counters.md](counters.md) lists them |
| Which function misses? | not on Windows | [counters.md](counters.md), "By function" |

## Steps

1. `python3 tools/perf/uprof.py doctor`. Go on if it exits 0 and says `ready` for each set
   that you want. If not, read [setup.md](setup.md), which needs the owner.
2. `tools/check.py build -p windows-clang TARGET`: optimized, with the PDB that gives
   functions their names.
3. Profile one benchmark. Choose the iterations so that a run takes 2 to 10 s:

   ```sh
   python3 tools/perf/uprof.py bench LABEL --cpu 6 --counters core --counters memory \
     --binary build/windows-clang/vtr/random/random_bench.exe \
     --filter siphash24 --iterations 200000000
   ```

   For another program: `run LABEL --cpu N [--counters SET] -- PROGRAM.exe ARG...`. It
   must end by itself. A server does not: for those of the benchmark suite, vtr's among
   them, `benchmarks/suite/suite_trace.py vtr --windows --databases vtr-databases` starts
   the load too (`uprof.watch()` attaches to a program that runs).
4. Act on the exit status. 0: the summary is printed. 75: the machine was busy and nothing
   was measured; try later. 1: read `error:` in the output, fix that, and use a new label.
5. To see it again: `show build/uprof/LABEL --top 10`. Do not print `report.csv`.

A label is used once. The tool takes the machine lock itself: never wrap it in `lock.py
run`. It does a warmup, then three times one timer collection and one more run for each
set of counters. Each step may take 120 s (`--timeout`).

## Reading the result

- **Functions:** a sample is 1 ms, so 0.01 s is ten of them, which is noise. Inlined code
  counts for the function that holds it. `ntdll.dll!0x18003c579` has no symbols.
- **Counters** are of the whole program, start-up included, as the median of the runs.
  `spread` is the largest less the smallest, over the median. Do not report a difference
  between two profiles that is smaller than either's spread.
- **On a busy machine** only instructions, branches and ops can be compared. The lock sees
  WSL's load and not what Windows runs.
- **None of it is a speed claim.**

## Never

- An `AMDuProfCLI.exe` subcommand with `-h` from WSL: it waits for a key. Its help is in
  the `Help\text` folder beside it. `info --list pmu-events` waits too.
- An argument with a space: uProf would split it, so the tool refuses it. Take a word of
  the benchmark's name for `--filter`.
- A secret in `--env` or `--input`: both are saved.
- Turning WSL2 or Hyper-V off, changing boot settings, the registry or the runner, or
  patching uProf: those are the owner's to decide.

## What is saved

`build/uprof/LABEL/` holds `manifest.json` (commands, status, revision, hashes, counts),
`source.patch`, `load.json`, and for each run `report.csv`, `hotspots.csv`,
`counters-SET.json`, the raw session and the logs. For `run`, read `collection.stdout`:
uProf exits 0 even when the program failed, and only `bench` checks its result line.

`--input FILE` copies a file, such as a DLL of your own, beside the program, whose working
directory is that folder. `--env KEY=VALUE` passes a variable. The program runs from a copy
under `%LOCALAPPDATA%\vtr-uprof`, which is removed, and is stopped after a failure. If the
tool itself is killed with SIGKILL, look for the program in Task Manager.
