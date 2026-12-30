---
name: profile-vtune
description: Profile vtr Linux workloads with VTune hardware counters, fixed benchmark iterations, saved artifacts and compact reports. Use to locate CPU hotspots or investigate a performance regression.
---

# Profile with VTune

Use `python3 tools/perf/vtune.py`; raw VTune progress stays in artifacts. Start with
`doctor`. This checks installation and kernel settings; a successful collection proves
CPU compatibility and hardware access. The Haswell development laptop needs VTune
2025.1: newer 2026.8 rejects its CPU. The script prefers the tested 2025.1 installation;
override with `--vtune PATH` before the subcommand or `VTR_VTUNE`. Its failed optional
socperf module build does not prevent driverless Perf collection. Do not change sysctls,
install modules, or run the workload as root as part of profiling.

1. Identify the target with `tools/check.py list WORD`. Build it through
   `tools/check.py build -p linux-clang TARGET`. That preset is optimized with symbols.
   Build before collecting. Read the benchmark/workload to select its fixed input,
   seed and iteration count; time-based calibration is unsuitable for comparisons.
2. Check `python3 tools/perf/lock.py status` and arrange a quiet machine using the
   project's `measure` workflow. The script takes that same lock itself; never wrap it
   in `lock.py run`. Refusal (75) means retry later. It cannot reserve CPU cores or
   stop unrelated builds; CPU affinity pins the workload and its children, not VTune.
3. Choose an available CPU from `doctor` output. Keep its SMT sibling idle. Run one
   filter selecting exactly one vtr benchmark with explicit fixed iterations:

   ```sh
   python3 tools/perf/vtune.py bench text-grid-base --cpu 2 \
     --binary build/linux-clang/vtr/text-grid/text_grid_bench \
     --filter 'paint one row' --iterations 1000000
   ```

   Default: one full unprofiled warmup, three hardware-hotspot collections with stacks,
   1 ms sampling, a 120 s limit per subprocess, 30 s quiet-machine wait. Choose enough
   iterations for several seconds of useful work. Short profiles are sampling noise;
   increase iterations, not the sampling frequency. `--runs 1` is a smoke check only.
   A zero/multiple-match filter fails before collection. Labels cannot be reused.
4. For another Linux workload use `run LABEL --cpu N -- WORKLOAD ARG...`. The workload
   must be self-contained and terminate: include its deterministic client driver if it is
   a server. For the servers of the benchmark suite, vtr's among them,
   `benchmarks/suite/suite_trace.py vtr --with vtune` starts the load and attaches to the
   server; without VTune, `--with samples` names the functions too. Each warmup/repetition
   executes the same argv. Use an executable path to the application, not a
   shell/interpreter wrapper, when possible: reports filter by that executable's process
   name. Multi-process applications with other process names need a separate analysis;
   this tool's default report excludes them. Declare input files with repeated
   `--input FILE`, environment controls with `--env KEY=VALUE`, working directory with
   `--cwd DIR`, and build metadata with `--build-dir DIR`. Relative workload
   executable/input paths resolve from the caller; the workload runs in `--cwd`
   (repository root by default). Profiling inherits other environment variables; the
   manifest records selected controls, not a full replay environment. Do not put secrets
   in argv or `--env`: both are saved.
5. Read the compact console summary or `show build/vtune/LABEL --top 10`. It displays
   metrics for every repetition and top functions for the first. Only inspect named
   artifacts/ranges when investigating a question. Do not cat raw logs or entire CSVs.

Artifacts live in ignored `build/vtune/LABEL/`: `manifest.json` has exact commands,
status, source revision/dirty state, binary/input hashes and selected environment;
`source.patch` plus untracked hashes identify uncommitted changes. `CMakeCache.txt`,
when available, records compiler/build settings. This records provenance, but does not
prove a binary was rebuilt from that revision: build it immediately before collection.
`load.json` samples load and build activity throughout; `lock.log` records admission
and release load. Each `run-NN/` retains raw results, command exit codes, output and
`summary.csv` / top 1000 `hotspots.csv` rows. Failed/time-out results stay for diagnosis
and are never marked complete. Interrupted collectors are killed as a process group;
partial data is not resumed automatically. An externally killed wrapper can leave a
`running` manifest: treat it as incomplete.

For a comparison keep host, tool version, CPU, build flags, argv, seed, inputs,
environment, warmup and iteration count identical; use separate labels at each revision.
Inspect every repetition and load samples, including concurrent builders. The lock
checks admission only. Sampling and frequency/thermal state vary even with fixed inputs;
these are diagnostic profiles, not deterministic counts or an unprofiled timing gate.
Use the existing `measure` workflow for speed claims and `insn.py` for deterministic
Callgrind instruction counts. Kernel-symbol warnings restrict kernel attribution;
missing application debug information restricts source attribution. Retain warnings
with the result and describe limitations in any finding.
