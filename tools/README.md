# tools

Development tooling. Unlike the libraries, tools may use third-party dependencies.

Everyday entry points. Each prints one `[ok]`/`[FAIL]` line per step, a short excerpt on
failure, and the path of the full log, so output stays small:

| Command | Purpose |
|---|---|
| `tools/check.py build [-p PRESET] [TARGET ...]` | Configure if needed and build. Failures show the first distinct compiler or linker errors. Log: `build/logs/`. |
| `tools/check.py test [-p PRESET] TEST [FILTER]` | Build what a ctest test needs and run it. FILTER selects test cases of a harness binary. Failures show failed checks with values, sanitizer reports and script errors. |
| `tools/check.py gate COMPONENT [--presets A,B]` | Every `new-library` gate for one component in one call: its tests on linux-gcc, linux-clang and linux-asan, the freestanding link probe, lint, the dependency rules and the standalone build. All steps run even after a failure. |
| `tools/check.py list [SUBSTR]` | ctest test names, `TEST_CASE` names (with file and line) and public headers containing SUBSTR, so names are looked up instead of guessed. |
| `tools/compliance/compliance.py show SPEC [PATTERN]` | Rows of one compliance matrix, one line each, filtered by a regex (a section, a keyword) or `--status`. `summary` counts statuses per matrix. |
| `tools/compliance/compliance.py check [SPEC ...]` | Rows that claim a requirement with no test cited, cite a test case that does not exist, name a symbol that is not in the tree, or use a status outside the vocabulary of `plan/rules.md`. |
| `tools/perf/ab.py run NAME`, `diff A B`, `list` | Before/after end-to-end performance: runs `examples/web-app/tests/perf_test.py`, saves the results with commit and load in `build/perf/`, and prints one table of changes. |
| `tools/soak/summary.py [DIR]` | A soak run's serial log reduced to a screenful: gauges first/last/min/max with leak marks, trouble counters that grew, failures. |
| `tools/wait.py --file LOG --until REGEX`, `--pid PID`, `--exists PATH` | Blocks until a log line, a process exit or a file, and prints one status line. For jobs the harness does not report on; replaces `sleep; cat`. |
| `tools/hooks/no_shell_edits.py` | Claude Code `PreToolUse` hook (registered in `.claude/settings.json`): refuses Bash commands that edit repository files (`sed -i`, redirects into sources, inline Python writers). `--self-test` checks its patterns. |
| `tools/check.py lint [--fix] [--all] [--base REF] [FILE ...]` | clang-format and clang-tidy on changed files (tidy covers every `.cpp` of a library whose header changed); with `--base`, the files changed since REF (CI's `lint` job). |
| `tools/coverage/coverage.py [--no-build] [--uncovered LIB] [--html DIR]` | Source-based coverage per library over the `linux-coverage` preset's tests and fuzz corpus replays; `--uncovered` lists line ranges. Results: `research/coverage.md`. |
| `tools/ci.sh [stage]` | Every CI stage, or one. One line per stage; logs in `build/ci-logs/`. `VTR_CI_VERBOSE=1` streams the output. `.github/workflows/ci.yml` runs the stages on every push; `scheduled.yml` runs a fuzz campaign, the simulated week and the netem matrix nightly. |
| `tools/netns/m1_lab.py` | Network debugging lab: a composition in a namespace with dnsmasq, optional packet capture, commands run against it, artifacts kept. |

Components:

- `check-deps/`: dependency-rule checker (`rules.json`).
- `footprint/`: binary content reports and gates (sections, symbols).
- `image-builder/`: ELF to PE/COFF conversion and the FAT ESP image.
- `netns/`: unprivileged network namespace helpers (`netns.py`), the dnsmasq
  `nosetgroups` shim, `run_in_netns.py` and the lab.
- `test-runner/`: boots images under QEMU and asserts on serial output (`qemu_run.py`).
- `testing/`, `bench/`: the in-tree test harness and benchmark harness.
