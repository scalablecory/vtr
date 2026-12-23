---
name: profile-uprof
description: Profile vtr's Windows builds with AMD uProf from WSL - which functions a windows-clang program spends its time in, by timer samples, with fixed benchmark work and saved reports. Use to find CPU hotspots of a Windows build on an AMD machine; it gives no hardware counters while WSL2 is enabled.
---

# Profile with uProf

Use `python3 tools/perf/uprof.py`, from WSL, as the normal user. It answers one question:
where does a Windows program spend its time? For a Linux program use `profile-vtune` or
`insn.py`; for a speed claim use `measure`.

**What works on the PC** (uProf 6.0.1520, Windows 11, checked 2026-12-23):

| Wanted | Result |
|---|---|
| Timer samples (`--config tbp`, 1 ms) of a program uProf starts | Works, without elevation |
| Hardware counters (`assess`, `cpi`) | Refused: "Only timer-based profiling (TBP) is available when WSL2 is enabled" |
| uProf inside WSL | Not tried; AMD's guide does not mention WSL |
| Counters in WSL2 itself | Linux perf events count cycles, instructions, branch misses and ops there (`perf_event_open`), so count a Linux build of the same code |

`info --system` prints "EBP Supported: Yes" all the same; only a collection shows the
refusal. Do not turn WSL2 off, change boot settings, elevate, or use another project's
profiling service to get counters: those are the owner's to decide.

1. Run `doctor`. Never run an `AMDuProfCLI.exe` subcommand with `-h` from WSL: it waits
   for a key. Its help is in the `Help\text` folder beside the program.
2. Build the target with `tools/check.py build -p windows-clang TARGET`. That preset is
   optimized and writes the PDB that gives functions their names.
3. Choose an iteration count that runs for several seconds, then profile exactly one
   benchmark:

   ```sh
   python3 tools/perf/uprof.py bench siphash-base --cpu 6 \
     --binary build/windows-clang/vtr/random/random_bench.exe \
     --filter siphash24 --iterations 200000000
   ```

   The default is one warmup and three collections, 120 s for each step and 30 s of
   waiting for a quiet machine. A report takes about 9 s beside its collection. The tool
   takes the machine lock itself, so never wrap it in `lock.py run`; 75 means refused,
   try later. The lock sees WSL's load only, not what Windows runs.
4. For another program use `run LABEL --cpu N -- PROGRAM.exe ARG...`. It must end by
   itself. uProf exits 0 even when the program fails, so for `run` read
   `collection.stdout`; `bench` checks its result line. `--input FILE` copies a file
   beside the program, whose working directory is that folder. `--env KEY=VALUE` passes
   a variable. Both are saved, so put no secret there. A DLL of your own needs `--input`.
5. Read the summary, or `show build/uprof/LABEL --top 10`. Do not print `report.csv`.

`build/uprof/LABEL/` holds `manifest.json` (commands, status, revision, hashes),
`source.patch`, `load.json`, and for each run the raw session, `report.csv`,
`hotspots.csv` and the logs. The program runs from a copy under
`%LOCALAPPDATA%\vtr-uprof`, which is removed. After a failure the tool also stops that
copy, because Windows keeps it running when uProf is killed from WSL. If the tool itself
is killed with SIGKILL, look for the program in Task Manager.

A function with few samples is noise: at 1 ms, 0.01 s is ten of them. Inlined code counts
for the function that holds it. A name such as `ntdll.dll!0x18003c579` has no symbols.
