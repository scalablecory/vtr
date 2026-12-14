# tools

Development tooling. Unlike the libraries, tools may use third-party dependencies.

Everyday entry points. Each prints one `[ok]`/`[FAIL]` line per step, a short excerpt on
failure, and the path of the full log, so output stays small:

| Command | Purpose |
|---|---|
| `tools/check.py build [-p PRESET] [-k] [TARGET ...]` | Configure if needed and build. Failures show the first distinct compiler or linker errors; `-k` keeps going and lists up to 40 (after a move or rename). Log: `build/logs/`. |
| `tools/check.py test [-p PRESET] [--timeout S] TEST[,TEST...] [FILTER]` | Build what the ctest tests need and run them. FILTER selects test cases of one harness binary. Failures show failed checks with values, sanitizer reports and script errors. A run with no test case, or a skipped test, is not a pass. |
| `tools/check.py gate COMPONENT [--presets A,B] [--no-fix]` | Every `new-library` gate for one component in one call: format (rewriting changed files unless `--no-fix`) and tidy, its tests on linux-gcc, linux-clang and linux-asan (regenerated first, so new tests run; a skip fails), the freestanding link probe, the dependency rules, the standalone build and the release check. All steps run even after a failure. |
| `tools/check.py list [SUBSTR]` | Components (directory, target, include path, namespace), ctest test names, `TEST_CASE` names (with file and line; wrapped names joined) and public headers containing SUBSTR, so names are looked up instead of guessed. Never configures: test names come from ctest when the preset is configured in this checkout, else from the CMake files (`tools/cmake_tests.py`, a small interpreter of the tree's CMake; `--self-test` compares it with ctest in every configured preset; it keeps empty list items where CMake does, in `list()`, `foreach(IN LISTS)` and `if(IN_LIST)`; `test_sources()` gives each test's executable's sources and `case_names()` a file's `TEST_CASE` names, for `mutate.py --check-spec`: tests `tools/tests/test_cmake_tests.py`, mutations `tools/tests/cmake_tests_mutations.json`, 10, all killed). |
| `tools/mutate.py FILE --from OLD --to NEW TEST [FILTER]`, `--cmd 'COMMAND'`, `--spec F`, `--restore` | Mutation check: breaks the code, runs the test (or, with `--cmd`, any command such as a Python tool's unit tests), restores the file byte for byte whatever happens; `[killed]`, `[SURVIVED]` or `[INVALID]` per mutation. Each distinct oracle first runs once on the unmodified tree, and a failing one refuses the run (`[BASELINE FAILS]`; `--no-baseline` skips it). A spec entry's `preset` overrides `-p` (a mutation only Clang kills, a test only a cross preset registers), its `timeout` the `--cmd` limit; `"expect": "survives"` records an unkillable mutant (`[survives]`, a pass; killed, a failure). `--check-spec [SPEC...]` (or `--spec F --check`) validates specs with no build: each entry's `from` once in its file, an oracle, a known `expect`, its `test` a ctest name of its preset and its `filter` part of a `TEST_CASE` name of that test (read from the CMake files); with no SPEC, every tracked `*mutations.json` outside `plan/` (in `ci.sh deps`, about 2 s). Selection: `--spec F --since REV` (entries added or changed since REV), `--only N[,N...]` (entry indices, as each line's `#N`), `--match REGEX` (file, why, test, filter, cmd or from). `--compile` compiles every mutant first (a `.py` file, or one translation unit from `build/PRESET`'s compile database, for a header one that includes it) and reports one that does not build `[INVALID]` before any oracle runs; `--check --compile` does only that. `--at REV` runs in a worktree of REV kept in `build/mutate-at/` (a survivor that predates a change). `--union SPEC [OTHER...]` merges specs, or the two sides of a conflicted SPEC. Oracles run with `PYTHONDONTWRITEBYTECODE`, and a mutated `.py` file's bytecode is deleted on write and restore. `FILE --from A --to B TEST\|--cmd C --append-to SPEC --why TEXT` writes the entry into SPEC once it is killed. The code is the package `tools/mutate/` (`apply`, `oracle` with the baseline and the verdicts, `compile`, `spec`, `cli`); `tools/mutate.py` is its entry point. Tests: `tools/tests/test_mutate_*.py`, one file per module; mutations: `tools/tests/mutate_mutations.json` (50, all killed). |
| `tools/check-release/check_release.py build/linux-gcc [--only NAME] [-v]` | The release check (`ci.sh release`, `check.py gate`): per component the release fields, then the README and convention scans of `readme_checks.py` (`## Files` both ways, the `Names:` line, backticked names resolving, compliance matrices named, the fixed heading set, test file names, a `valid()` beside each config struct). Their backlog is held in `ratchet.json`, which only shrinks. Prints failures, one remedy line per failing scan and a count; test names come from the CMake files of every preset, so nothing needs configuring but linux-gcc. Tests: `tools/tests/test_check_release.py`; mutations: `tools/tests/check_release_mutations.json`. |
| `tools/interop/fetch-ntpsec.sh` | Fetches ntpsec (ntpd, ntpdig) into `build/interop/ntpsec` without root, for `ntp_interop_ntpsec` (the package conflicts with chrony, so it is not installed). |
| `tools/reference/setup.sh`, `tools/reference/python SCRIPT` | The pinned environment for tests' reference generators (`tests/reference.py`; decision 0034): setup makes it, `python` runs a generator in it. |
| `tools/probe.py FILE.cpp [--link A,B] [--cxx gcc\|clang] [--flags ...]` | Compiles and runs a scratch experiment against every include directory with the project's language and floating-point flags; binary in `build/probe/`. |
| `tools/adhoc.py list`, `close BRANCH --merged C\|--parked\|--abandoned WHY` | Ad-hoc branches: index and document status (and whether they agree), open items, worktree; `close` updates both and prints the open items to carry into the roadmap. |
| `tools/sessions/digest.py SESSION.jsonl [--summary\|--around N\|--find TITLE]` | Reduces a Claude Code transcript to a timeline, one line per event, for reviewing sessions (`plan/reviews/`). |
| `tools/sessions/stats.py [--since T] [--until T] [--json]` | The four workability numbers (calls before the first edit, searches, text read, tool error rate), medians per session for leads and sub-agents, over this project's transcripts; phase 13h's E2 takes them before and after a change to the instructions. Tests: `tools/tests/test_session_stats.py`. |
| `tools/release/bump.py --version V --level L --milestone M --from OLD\|NAME... [--dry-run]` | A release bump in one step: each component's `project()` version, README `Status:` line and CHANGELOG entry; nothing is written if any component cannot be bumped. |
| `tools/compliance/compliance.py show SPEC [PATTERN]` | Rows of one compliance matrix, one line each, filtered by a regex (a section, a keyword) or `--status`. `summary` counts statuses per matrix. |
| `tools/compliance/compliance.py check [SPEC ...]` | Rows that claim a requirement with no test cited, cite a test case that does not exist, name a symbol that is not in the tree, or use a status outside the vocabulary of `plan/rules.md`. |
| `tools/check-deps/typeinfo_names.py [BUILD_DIR ...]` | Every compile command of each configured no-OS tree (`VTR_FREESTANDING` on) defines `__GXX_MERGED_TYPEINFO_NAMES=1`, so no translation unit gets a second, character-comparing `type_info::operator==` (in `ci.sh deps`; an unbuilt tree is skipped). Tests: `tools/tests/test_typeinfo_names.py`; mutations: `tools/tests/typeinfo_names_mutations.json` (6, all killed). |
| `tools/check-deps/exception_flags.py [FILE ...]` | No tracked CMake file, script or JSON outside `cmake/` (and the documents' directories) turns exceptions or RTTI off (decision 0096), unless the line or the comment lines directly above it say `exceptions-off: <reason>`; comment lines are skipped (in `ci.sh deps`). Tests: `tools/tests/test_exception_flags.py`; mutations: `tools/tests/exception_flags_mutations.json` (9, all killed). |
| `tools/decisions.py check\|governs [--write]\|items NNNN\|number NNNN` | Decision records: `check` (in `ci.sh compliance`) fails on a missing or stale `Governs:` line or a citation of an item a record does not number; `governs --write` fills the lines from the records' citations in code, CMake and docs; `items` lists a record's numbered sub-decisions; `number` numbers new ones. Tests: `tools/tests/test_decisions.py`. |
| `tools/check-deps/docs_check.py [rows] [links] [paths] [ticks]`, `--prune` | The documents, with no build tree (in `ci.sh deps`, under a second): every component directory has a row in its parent README; relative links and their `#anchors` resolve; repository paths in code spans exist (from the root, the file, or for `tests/`, `examples/`, `benchmarks/` some component; ratchet: `check-deps/missing-paths.json`, which `--prune` shrinks; reviews, self-reviews and `plan/history.md` exempt); no ticked plan item says `partial:` or `untested`. Tests: `tools/tests/test_docs_check.py`; mutations: `tools/tests/docs_check_mutations.json` (21, all killed). |
| `tools/interim.py [ITEM]`, `variants` | Interim sentences, true only until a phase 13j item lands: each carries the fixed marker `until 13j's E<n>`, and the item's commit lists its own (`tools/interim.py E6`) and rewrites them. `variants` lists interim wording that misses the marker (an item named after "until", "once" or "before" in another spelling) and exits 1. Tests: `tools/tests/test_interim.py`; mutations: `tools/tests/interim_mutations.json` (9, all killed). |
| `tools/indexes.py check\|write [reviews\|compliance\|decisions]`, `open REPORT` | The generated indexes (`plan/reviews/README.md`, the compliance and decision indexes), between `<!-- generated by tools/indexes.py -->` markers; `check` (in `ci.sh deps`) fails when one is stale. Review rows come from each report's `Index:` line and the plan's checkbox items; `open` lists a report's ids with their state. Tests: `tools/tests/test_indexes.py`; mutations: `tools/tests/indexes_mutations.json` (13, all killed). |
| `tools/perf/ab.py run NAME`, `diff A B`, `list` | Before/after end-to-end performance: runs `examples/web-app/tests/perf_test.py`, saves the results with commit and load in `build/perf/`, and prints one table of changes. |
| `tools/soak/summary.py [DIR]` | A soak run's serial log reduced to a screenful: gauges first/last/min/max with leak marks, trouble counters that grew, failures. |
| `tools/wait.py --file LOG --until REGEX`, `--pid PID`, `--match REGEX`, `--exists PATH` | Blocks until a log line, a process exit (`--match`: every process whose command line matches) or a file, and prints one status line. For jobs the harness does not report on; replaces `sleep; cat`. One call waits at most `--cap` seconds (100, under the Bash tool's 120 s limit), then prints `[waiting]` with the command that resumes from where it stopped and exits 3; `--cap 0` in a background or longer-timeout call. Tests: `python3 -m unittest discover -s tools/tests -p test_wait.py`; mutations: `tools/mutate.py --spec tools/tests/wait_mutations.json` (eleven, all killed, 55 s: each test bounds its wait by a small `--timeout`, and the oracle stops at the first failure). |
| `tools/hooks/no_shell_edits.py` | Claude Code `PreToolUse` hook (registered in `.claude/settings.json`): refuses Bash commands that edit files of a vtr checkout outside its `build/` (`sed -i`, redirects into sources, inline Python writers), resolving paths against the command's directory; scratch files elsewhere are allowed. `--self-test` checks its patterns. |
| `tools/hooks/no_conflict_markers.py` | `PreToolUse` hook: refuses a `git commit` (or `rebase`/`merge --continue`) that would record merge conflict markers (`git diff --check`). `--self-test` checks its patterns. |
| `tools/check.py lint [--fix] [--all] [--base REF] [FILE ...]` | clang-format and clang-tidy on changed files (tidy covers every `.cpp` of a library whose header changed); with `--base`, the files changed since REF (CI's `lint` job). Also the source checks of `tools/lint/source_lint.py` on the changed C++ and CMake files, which fail it (with `--format-only` too). |
| `tools/lint/source_lint.py [--checks A,B] FILE ...`, `--all`, `--prune`, `--record`, `--coverage [SUBSTR]` | The source checks of `check.py lint`, a text scan with no build (one file in about 0.2 s; the tree in seconds, in `ci.sh deps` with `--all`): `size` (the size rule), `history` (review ids, phases and project dates in comments, test names and CMake comments), `header-comment` and `type-comment` (public API comments), `header-bodies` (a public header over 400 non-blank lines, half in bodies), `stranded-comment` (a function's comment left above a type), `short-name` and `out-name` (names and outputs, `.claude/rules/code.md`), `heavy-include` (`<memory>`, `<chrono>`, `<thread>` and the stream headers in a header under `include/`), `find-python` (a `find_package(Python3)` outside `cmake/vtr.cmake`), `noreturn-nothrow` (a function of `libraries/core/unwind` or `cxxabi` both `[[noreturn]]` and `noexcept`; one no exception leaves is marked `// NOLINT(noreturn-nothrow)`). Each holds its backlog in `tools/lint/ratchet.json` (the size rule in `tools/size/exceptions.json`), which only shrinks: a new finding fails, and so does an entry no longer found (`--prune` drops them). Each failure prints file and line, each failing check one remedy with an example. `--coverage` reports public API comment coverage per component. Tests: `tools/tests/test_source_lint.py`; mutations: `tools/tests/source_lint_mutations.json` (71, all killed). `--record --checks A` records a new check's backlog, refused once the check has entries. |
| `tools/size/size_check.py [FILE ...]`, `--prune`, `--record`, `--self-test` | The size rule's scanner and its own report: files over 1,000 lines (tests 1,500) and functions over 150, by a brace-matching scan; fails on an outlier not in `tools/size/exceptions.json`, one grown past its entry, or a stale entry; `--prune` drops and lowers entries, never adds. |
| `tools/coverage/coverage.py [--no-build] [--uncovered LIB] [--html DIR]` | Source-based coverage per library over the `linux-coverage` preset's tests and fuzz corpus replays; `--uncovered` lists line ranges. Results: `research/coverage.md`. |
| `tools/ci.sh [tier or stage]` | Three tiers (`tools/ci/run.py`): `inner <component>` (under 5 minutes: one module on linux-gcc), `outer` (under 20 minutes: format, deps, compliance, tidy, linux-gcc, linux-clang, TSan, FMA, kvm-x86_64) and `last-line` (under 60 minutes: also ASan, fuzz, every other preset, standalone, release, packages). Outer and last line run each unit (test per preset, file to format or tidy, library built alone, fuzz target) only when what it executes changed since it last passed (ledgers in `build/ci-state/`); work left at the deadline carries over. `tools/ci.sh status [tier]` lists what is left at this tree. With a stage name, that stage in full (the GitHub workflow's jobs); `build-test <preset>...` runs the tests the tiers select for each (`PRESETS` in `run.py`, through `run.py ctest`), and fails when that selection lists none; it stops at the first failed preset, or with `--keep-going` runs them all and ends with a line naming the failed ones (tests `tools/tests/test_ci_sh.py`, mutations `tools/tests/ci_sh_mutations.json`, 5, all killed). One line per stage; logs in `build/ci-logs/` (`VTR_CI_LOGS` moves them). `VTR_CI_VERBOSE=1` streams the output. `.github/workflows/ci.yml` runs the stages on every push; `scheduled.yml` runs a fuzz campaign, the simulated week and the netem matrix nightly. |
| `tools/run.py APP [--host linux\|uefi-x86_64\|uefi-aarch64] [--port N] [--preset P] [--build-dir D] [--no-build] [--interface IF]` | Runs an application to try it: builds its target (`check.py build`), then starts it as a Linux process on port N (default 8080; `--interface`, default `lo`, is where it advertises over mDNS), or boots its UEFI image under QEMU (`kvm-x86_64` under KVM, `qemu-aarch64` under TCG) with host loopback port N forwarded to the guest's HTTP port over QEMU's user-mode network, whose DHCP server gives the image 10.0.2.15. No timeout; prints the URL, and Ctrl-C stops it. The applications are the entries of `tools/run_apps.json` (target, artifact file and Linux arguments per host). Tests: `tools/tests/test_run.py`, and `run_serve_uefi` boots the web app (`tools/tests/run_serve.py`); mutations: `tools/tests/run_mutations.json`. |
| `tools/netns/m1_lab.py` | Network debugging lab: a composition in a namespace with dnsmasq, optional packet capture, commands run against it, artifacts kept. |

Components:

- `check-deps/`: dependency-rule checker (`rules.json`), and the ratchet of includes of
  another component's `tests/`, `examples/`, `fuzz/` or `detail/`
  (`foreign-includes.json`; tests `tools/tests/test_check_deps.py`, mutations
  `tools/tests/check_deps_mutations.json`, 8, all killed); `docs_check.py` (above).
  Every `tools/tests/test_*.py` runs in `ci.sh deps`.
- `footprint/`: binary content reports and gates (sections, symbols), and
  `unwind_check.py BINARY [--runtime ARCHIVE]`, the post-link check that every function
  and assembly entry label in a no-OS image has an unwind entry (decision 0096 item 1;
  the `.eh_frame_hdr` search on DWARF targets, `.ARM.exidx` on Cortex-M), run as
  `<image>_unwind_tables` for every image (`cmake/vtr-native.cmake`); the stubs that must
  have none are listed with their reasons in `unwind_exempt.json`. Tests
  `tools/tests/test_unwind_check.py`, mutations `tools/tests/unwind_check_mutations.json`
  (14, all killed). `footprint.py check --max-size REGEX=BYTES` bounds the summed size
  of the symbols a pattern matches (`freestanding_link_probe_cxxabi_state`: the C++
  runtime's per-core state), and `--alias NAME=TARGET` that a weak alias is still at its
  target's address (`interrupt_hook_unused_footprint`: an image without an interrupt hook
  keeps the HAL's route); tests `tools/tests/test_footprint.py`, mutations
  `tools/tests/footprint_mutations.json`, 11, all killed. `propagating_saves.py IMAGE
  [SYMBOL...]` disassembles a Cortex-M image's propagating exception entries and fails
  one that writes a callee-saved register it does not push (`cortex_m_propagating_saves`;
  tests `tools/tests/test_propagating_saves.py`, mutations
  `tools/tests/propagating_saves_mutations.json`, 9, all killed).
- `frames/`: coroutine frame sizes from a binary's DWARF (`frames.py list BINARY
  [REGEX] [--members N] [--instances] [--nested]`: each instantiation's frame, and the
  tree of callee frames elided into each, `xN` for one callee nested N times) and
  per-coroutine budgets (`frames.py check SPEC BINARY KEY`, the `http_frames` test with
  `libraries/net/http/tests/frames.json`; a spec's `exclude` leaves a test's elided
  handler frames out); `check ... --propose` prints budgets for KEY (measured plus 64,
  rounded up to 64) in place of the verdict, and `budget SPEC BINARY KEY` writes them
  into the spec, listing each that changed; `frames.py elided BINARY [REGEX]` names each
  coroutine elided into a caller, with its callers; `frames.py diff BEFORE AFTER
  [REGEX]` lists the coroutines whose frame grew or shrank between two binaries, then the
  new and gone ones; tests `tools/tests/test_frames.py`, mutations
  `tools/tests/frames_mutations.json`, 29, all killed.
- `lint/`: the source checks (`source_lint.py`, above), their C++ declaration scanner
  (`cxx.py`) and their ratchet (`ratchet.json`).
- `image-builder/`: ELF to PE/COFF conversion and the FAT ESP image.
- `netns/`: unprivileged network namespace helpers (`netns.py`), the dnsmasq
  `nosetgroups` shim, `run_in_netns.py` and the lab.
- [`test-runner/`](test-runner/README.md): boots images under QEMU and asserts on serial
  output (`qemu_run.py`: targets, flags, exit protocol).
- `testing/`, `bench/`: the in-tree test harness and benchmark harness.
- `tests/`: unit tests of the Python tools (`python3 -m unittest discover -s tools/tests`).

## Build targets of script tests

Script tests with known build prerequisites can declare CTest labels such as
`build-target:contour_wav` (one label per target). `check.py test` builds those
targets and native test binaries, avoiding an unrelated whole-tree build for a
Python integration driver. Legacy QEMU/netns scripts without declarations retain
the whole-tree fallback. Regression checks:
`python3 -m unittest discover -s tools/tests -p test_check_targets.py -v`; mutations:
`tools/tests/check_mutations.json` (their CMake oracle is
`tools/tests/build_target_labels.py PRESET TEST=TARGET ...`, which with `--unlabelled`
lists the tests that have no label).

In a fresh tree ctest gives no command for a test whose executable does not exist yet.
The test helpers of `cmake/vtr.cmake` label each test with its target, and for a
hand-written `add_test` of a target (the web app's `m1_sim_*`) `check.py` reads the
command from `CTestTestfile.cmake`, so a fresh tree builds the test's closure, not the
tree.
