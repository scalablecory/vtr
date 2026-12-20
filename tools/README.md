# tools

Development tooling. Unlike the libraries, tools may use third-party dependencies.

`tools/ci/setup-github.sh --ordinary` delivers the four ordinary HTTP/2 and QUIC
interoperability tests' peers on Ubuntu 24.04 x86-64 / Python 3.12. It installs
OpenSSL, curl and venv support, then runs `tools/interop/fetch-ordinary.sh`.
The helper prints the curl executable selected from PATH and its features, requires
HTTP2 support before downloading artifacts, verifies both recorded h2spec identities,
and recreates aioquic from the complete hashed wheel lock in
`tools/interop/aioquic-requirements.txt`. It does not trust a restored tool cache.
GCC full tests and checks/Clang select this profile; other profiles omit it.
Verification: `tools/tests/test_ordinary_peers.py`,
`tools/tests/test_cold_prereqs.py`; mutations:
`tools/tests/ordinary_peers_mutations.json`, `tools/tests/cold_prereqs_mutations.json`.

Everyday entry points. Each prints one `[ok]`/`[FAIL]` line per step, a short excerpt on
failure, and the path of the full log, so output stays small:

| Command | Purpose |
|---|---|
| `tools/check.py build [-p PRESET] [-k] [--lib COMPONENT[,...]] [TARGET[,TARGET...] ...]` | Configure if needed and build the targets (separated by commas, as `check.py test` takes tests, or by spaces). `--lib A,B` adds those components' libraries (`vtr_<name>`, a `-` as `_`; what `probe.py --link` reads), skipping a header-only one (no `src/`) with a line. Failures show the first distinct compiler or linker errors; `-k` keeps going and lists up to 40 (after a move or rename). The status line says what ninja did (`N steps` or `up to date`; ccache hits make a real rebuild take 0.2 s), and a dry run afterwards (`ninja -n -d explain`) fails the build when a compile or link step of the named targets is still out of date (a POST_BUILD command, such as a UEFI image's `.efi` and ESP, runs in its link step), or a custom command's output (`add_custom_command(OUTPUT ...)`) is missing, older than an input, or built by another command line; one dirty only because an always-run `add_custom_target` precedes it is not counted. Log: `build/logs/`. Tests: `tools/tests/test_check_build.py`; mutations: `tools/tests/check_mutations.json`. |
| `tools/check.py test [-p PRESET] [--timeout S] [--skip-missing] TEST[,TEST...] [FILTER]`, `test [--like WORD] [--component-set A,B] [TEST,...]` | Build what the ctest tests need and run them. TEST names are exact; FILTER is a substring of test-case names (not a glob or regex) of one harness binary. `--like WORD` adds every test of the preset whose name holds WORD (any case, as `check.py list WORD` shows them), `--component-set A,B` every test those components' CMake files add (`tools/cmake_tests.py`'s `test_dirs`), only those the preset registers; neither takes FILTER. With either, or `--skip-missing`, a TEST the preset does not register is left out with a `[skip]` line after one configure instead of failing the list. `test --plan TEST[,TEST...]` prints each test's build steps from `ninja -n` on its targets (the whole tree for a test with none), and the total for them all, and builds and runs nothing. Tests: `tools/tests/test_check_select.py`, `tools/tests/test_check_plan.py`, `tools/tests/test_check_keep_failed.py`. Failures show failed checks with values, sanitizer reports and script errors; a failed run's log is also kept as `build/logs/<preset>-test-<name>.failed-<YYYYMMDD-HHMMSS>.log` (the newest five per test), which the failure line names, so a passing rerun does not lose it. A run with no test case, or a skipped test, is not a pass. |
| `tools/check.py gate COMPONENT[,COMPONENT...] [--presets A,B] [--no-fix] [--only STEP[,STEP]] [--standalone]` | Every `new-library` gate for one component, or several, in one call: format (rewriting changed files unless `--no-fix`) and tidy, then `ci.sh deps`, which stops the gate when it fails (before any configure or build); then each component's tests on linux-gcc, linux-clang and linux-asan (regenerated first, so new tests run; a skip fails), its standalone build and release check, and the freestanding link probe. Lint, deps and the probe run once for all the components (an unknown name stops it before anything runs); with several, a verdict line per component precedes the overall one, naming the steps it failed (`gate tcp: FAILED (tests linux-clang, release)`). After deps, all steps run even after a failure. The standalone step is skipped (`[skip] standalone NAME: ...`) when no CMake file its build reads changed since main's merge base: the component's `CMakeLists.txt` and `.cmake` files, those of every component it requires (its and its tests' `DEPS` and `vtr_require`, transitively), and anything under `cmake/`, uncommitted and untracked files included; `--standalone` runs it anyway (the last line's `ci.sh standalone` still builds every library alone). `--only STEP[,STEP]` runs only those of `lint`, `deps`, `tests`, `release`, `standalone` and `probe`, to rerun what failed (naming `standalone` runs it whatever changed); its last line names the steps that ran instead of "all steps passed". A header set (`cmake/registry.json`'s `header_sets`: `platforms/web-host`) gates by name too: its tests are those of the component `tested_by` names, on linux-gcc and linux-clang, its release check the README's, and it has no standalone or probe step. Tests: `tools/tests/test_check_targets.py`, `tools/tests/test_check_gate.py`; mutations: `tools/tests/check_mutations.json` (135: 134 killed, 1 expected survivor). |
| `tools/check.py list [--exact] [SUBSTR]` | Components (directory, target, include path, namespace), ctest test names, `TEST_CASE` names (with file and line; wrapped names joined) and public headers containing SUBSTR, so names are looked up instead of guessed. `--exact NAME` lists only NAME's own: the component NAME, tests NAME and `NAME_*`, headers under a `NAME/` directory or named `NAME.hpp`, cases `NAME: ...` (`sd` no longer matches gpsdo; tests `tools/tests/test_check_list.py`). Never configures: test names come from ctest when the preset is configured in this checkout, else from the CMake files (`tools/cmake_tests.py`, a small interpreter of the tree's CMake; `--self-test` compares it with ctest in every configured preset and, when they differ, names the missing, extra and duplicated tests (a name registered more times on one side, with both counts) or says only the order differs; it keeps empty list items where CMake does, in `list()`, `foreach(IN LISTS)` and `if(IN_LIST)`; `test_sources()` gives each test's executable's sources and `case_names()` a file's `TEST_CASE` names, for `mutate.py --check-spec`: tests `tools/tests/test_cmake_tests.py`, mutations `tools/tests/cmake_tests_mutations.json`, 19, all killed). |
| `tools/mutate.py FILE --from OLD --to NEW TEST [FILTER]`, `--cmd 'COMMAND'`, `--spec F[,F...]`, `--restore` | Mutation check: breaks the code, runs the test (or, with `--cmd`, any command such as a Python tool's unit tests), restores the file byte for byte whatever happens; `[killed]`, `[SURVIVED]` or `[INVALID]` per mutation. Each distinct oracle first runs once on the unmodified tree, and a failing one refuses the run (`[BASELINE FAILS]`; `--no-baseline` skips it). A spec entry's `preset` overrides `-p` (a mutation only Clang kills, a test only a cross preset registers), its `timeout` the `--cmd` limit (default 300 s; a `.py` or `.sh` mutant whose command builds nothing runs at most 5 times its oracle's baseline time, at least 20 s, so a mutant that makes a test slow is an `[INVALID]` hang in seconds; `--timeout S` or the entry's `timeout` sets it instead); `"expect": "survives"` records an unkillable mutant (`[survives]`, a pass; killed, a failure). `--check-spec [SPEC...]` (or `--spec F --check`) validates specs with no build: each entry's `from` once in its file (one found nowhere there is looked for in the other files of its component, and the report names where it moved), an oracle, a known `expect`, its `test` a ctest name of its preset and its `filter` part of a `TEST_CASE` name of that test (read from the CMake files); with no SPEC, every tracked `*mutations.json` outside `plan/` (in `ci.sh deps`, about 2 s); `--stats` adds the entries per oracle (`cmd` or the test's preset) and the tests and filters checked or not. `--quiet` (`-q`) leaves out the `[killed]` lines: what needs a look, and the summary. The verdict markers (a timeout, a failed build) are not read inside a unittest run's failure reports, which may quote them. `--spec A,B,C` (or `--spec A --spec B`: repeated options add up, as `--check-spec` ones do) runs several specs one after another, each oracle's baseline once, each entry labelled `SPEC#N` (`--only` takes one spec): a spec ends with its own `mutate: SPEC: N of M killed` line, so a run cut short keeps the finished specs' verdicts, and the last line is the run's; a spec whose baseline fails is refused and the others run (exit 1). `--list` prints the selected entries, `--estimate` (`--dry-run`) per spec the selected entries by oracle kind (`cmd`, `host`: a linux-* harness binary, `image`: a script test or a cross or kvm preset) and a rough cost (ctest's last time for a test, guessed rebuild and boot times in `tools/mutate/estimate.py`); neither runs, writes or takes the lock (`--since main --estimate` before a long run). `--check-spec --changed [REV]` checks the specs the branch changed since its merge base with REV (main), or that hold an entry whose file it changed. `--check-spec` also flags an entry whose `why` says it survives ("Survives:", "(survives: ...)", "SURVIVES on", "expected survivor") without `"expect": "survives"`. Selection: `--spec F --since REV` (the entries whose verdict may differ from REV's: added since REV, or whose mutated `file` or oracle changed since the merge base of REV and HEAD, uncommitted and untracked files included; an oracle's inputs are a `cmd`'s file words, globs expanded, or a test's executable's sources from `tools/cmake_tests.py` and the non-`.cpp` files beside them, or for a test with no executable (a script, a QEMU runner) every file of the directory whose CMake files add it, else the component's `tests/`; a `cmd` running `tools/check.py test NAME[,NAME] [-p PRESET]` takes those tests' inputs, not `tools/check.py`'s; an oracle input whose change is only to comments and blank lines, in a C, C++ or Python file, does not count); `--since REV` with no `--spec` does that over every tracked spec, naming only the specs it selects from (after a merge: `--since HEAD^1`), `--only N[,N...]` (entry indices, 0-based as each line's `#N`: the first entry is #0, which a run, `--list` and a `[STALE]` report say in a line), `--match REGEX` (file, why, test, filter, cmd or from), `--test NAME[,NAME...]` (the entries whose oracle is that test: one of a `test` list, a test a `cmd`'s `tools/check.py test` runs, or a word of the `cmd`, a glob there matching the files it names; with no `--spec`, from every tracked spec, naming only those it selects from); a selection first checks the whole spec as `--check-spec` does, prints its problems, runs the selected entries and exits 1, so a stale entry outside the selection shows before a commit. Every run compiles each mutant first (a `.py` file, or one translation unit from `build/PRESET`'s compile database, for a header one that includes it) and reports one that does not build `[INVALID]` before any oracle runs (one whose unit does not build unmutated either is `unchecked` and runs); `--no-compile` skips that, `--check --compile` does only that. `--at REV` runs in a worktree of REV kept in `build/mutate-at/` (a survivor that predates a change); with `--list`, `--indices` or `--estimate` it shows the specs as REV has them, selected in REV's tree. `--indices` prints only each spec's selected indices on one line (`SPEC: 0-3,7`), as `--only` takes them; `--only` takes ranges (`3-7`), `new` (the entries not in HEAD's copy of the spec) and `branch` (those not in its copy at the merge base of main and HEAD: the branch's entries, committed or not); the two words several specs take; when `new` selects nothing but the branch has committed entries, the "0 of N entries selected" line names `--only branch`; `--since REV --ignore-added` also leaves out a file added since REV (a new test source reselects no old entry). `--check-spec --with-patch PATCH`, or an entry's `"needs_patch": true` (the review's `X.patch` beside `X-mutations.json`) or a patch's path, lets a filter name a `TEST_CASE` that a review's patch adds; while an entry's patch does not exist yet (the review is writing it), the entry is checked, and runs, against the working tree, whose sources must hold the case (`--with-patch` naming a missing file is a problem). `tools/mutate/spec_text.py` rewrites a spec's entries in place, keeping its layout, for `--rename-prefix` and `tools/lint/move_entries.py`. A run that writes files (a mutant, `--restore`, `--check --compile`) holds a lock on its tree (`build/mutate/lock`, a flock holding its PID) and refuses to start beside a live one, naming its PID; a dead run's lock is taken over, and only the lock's holder restores leftover originals, so a second run never restores a live run's mutant. `--union SPEC [OTHER...]` merges specs, or the two sides of a conflicted SPEC. `--rename-prefix OLD NEW [--spec F] [--write]`, after a directory moved (an area rename): every entry's `file` under OLD and every path word under OLD in its `cmd` move under NEW, a dry run listing `SPEC#N FIELD: OLD -> NEW` per change unless `--write`, which writes the specs keeping their layout and checks them. Oracles run with `PYTHONDONTWRITEBYTECODE`, and a mutated `.py` file's bytecode is deleted on write and restore. `FILE --from A --to B TEST\|--cmd C --append-to SPEC --why TEXT` writes the entry into SPEC once it is killed. The code is the package `tools/mutate/` (`apply` with the lock, `oracle` with the baseline and the verdicts, `compile`, `spec`, `since`, `estimate`, `rename`, `cli`); `tools/mutate.py` is its entry point. Tests: `tools/tests/test_mutate_*.py`, one file per module; mutations: `python3 tools/mutate.py --spec tools/tests/mutate_mutations.json --quiet` (227 entries; the 35 added by the fourth tool batch, the 46 added or rewritten by the fifth, and the 205 selected `--since main` by the sixth (scaled limits, `--test`, unwritten review patches), all killed). |
| `tools/check-release/check_release.py build/linux-gcc [--only NAME] [-v]` | The release check (`ci.sh release`, `check.py gate`): per component the release fields (for a header set, `platforms/web-host`, only its README's sections and declaration lines), then the README and convention scans of `readme_checks.py` (`## Files` both ways, the `Names:` line, backticked names resolving, compliance matrices named, the fixed heading set, test file names, a `valid()` beside each config struct, and `case-counts`: each "(N cases)" that README.md or tests/README.md states for a test, as the backticked name before it or leading its list item, equals the `TEST_CASE`s of the test's linux-gcc sources or of the named file, counted in the text with no binary). Their backlog is held in `ratchet.json`, which only shrinks. Prints failures, one remedy line per failing scan and a count; test names come from the CMake files of every preset, so nothing needs configuring but linux-gcc. Tests: `tools/tests/test_check_release.py`; mutations: `tools/tests/check_release_mutations.json`. |
| `tools/interop/fetch-ntpsec.sh` | Fetches ntpsec (ntpd, ntpdig) into `build/interop/ntpsec` without root, for `ntp_interop_ntpsec` (the package conflicts with chrony, so it is not installed). |
| `tools/reference/setup.sh`, `tools/reference/python SCRIPT` | The pinned environment for tests' reference generators (`tests/reference.py`; decision 0034): setup makes it, `python` runs a generator in it. |
| `tools/reference/exact_double.py` (a module) | The exact reference for IEEE binary64 doubles in rational arithmetic, standard library only: a double's exact value, the nearest double to a rational or a decimal text (ties to even, overflow as `None`), leading digits, fixed-digit texts. Imported by path (`importlib`) by tests and review harnesses that check doubles (`libraries/core/charconv/tests/exact_oracle.py`, `tests/freestanding/charconv_cases.py`). Tests: `tools/tests/test_exact_double.py`; mutations: `tools/tests/exact_double_mutations.json` (12, all killed). |
| `tools/probe.py FILE.cpp [--link A,B] [--cxx gcc\|clang] [--flags ...] [--no-run] [-- ARGS...]` | Compiles and runs a scratch experiment against every include directory with the project's language and floating-point flags; binary in `build/probe/`. Everything after `--` goes to the program word for word, options before it included. Tests: `tools/tests/test_probe.py`; mutations: `tools/tests/probe_mutations.json` (5, all killed). |
| `tools/review_patch.py REPORT.md PATH... [--keep] [--force]` | A review's repro edits (made with Edit and Write) into a `.patch` beside its report: the uncommitted changes under each PATH, tracked files against HEAD and untracked ones as new files, the report and the patch left out; checks that the patch applies in reverse to the tree, then restores the tracked files (`git checkout`) and removes the new ones (`--keep` leaves them). An existing patch is refused without `--force`; no change exits 1. Tests: `tools/tests/test_review_patch.py`; mutations: `tools/tests/review_patch_mutations.json` (13, all killed). |
| `tools/adhoc.py list`, `close BRANCH --merged C\|--parked\|--abandoned WHY` | Ad-hoc branches: index and document status (and whether they agree), open items, worktree; `close` updates both and prints the open items to carry into the roadmap. |
| `tools/sessions/digest.py SESSION.jsonl [--summary\|--around N\|--find TITLE]` | Reduces a Claude Code transcript to a timeline, one line per event, for reviewing sessions (`plan/reviews/`). |
| `tools/sessions/stats.py [--since T] [--until T] [--json]` | The four workability numbers (calls before the first edit, searches, text read, tool error rate), medians per session for leads and sub-agents, over this project's transcripts; phase 13h's E2 takes them before and after a change to the instructions. Tests: `tools/tests/test_session_stats.py`. |
| `tools/release/bump.py --version V --level L --milestone M --from OLD\|NAME... [--dry-run]` | A release bump in one step: each component's `project()` version, README `Status:` line and CHANGELOG entry; nothing is written if any component cannot be bumped. |
| `tools/compliance/compliance.py show SPEC [PATTERN]` | Rows of one compliance matrix, one line each, filtered by a regex (a section, a keyword) or `--status`. `summary` counts statuses per matrix. |
| `tools/compliance/compliance.py check [SPEC ...]` | Rows that claim a requirement with no test cited, cite a test case that does not exist, name a symbol that is not in the tree, or use a status outside the vocabulary of `plan/rules.md`. `cases` checks only the cited test cases, over the matrices and the behaviour surveys (`surveys/`, column "Our test"), against the `TEST_CASE` names of the C++ sources and the `check('...')` names of the components' test scripts: a text scan of about 1.5 s, in `ci.sh deps`. Tests: `tools/tests/test_compliance.py`; mutations: `tools/tests/compliance_mutations.json` (12, all killed). |
| `tools/check-deps/typeinfo_names.py [BUILD_DIR ...]` | Every compile command of each configured no-OS tree (`VTR_FREESTANDING` on) defines `__GXX_MERGED_TYPEINFO_NAMES=1`, so no translation unit gets a second, character-comparing `type_info::operator==` (in `ci.sh deps`; an unbuilt tree is skipped). Tests: `tools/tests/test_typeinfo_names.py`; mutations: `tools/tests/typeinfo_names_mutations.json` (6, all killed). |
| `tools/check-deps/exception_flags.py [FILE ...]` | No tracked CMake file, script or JSON outside `cmake/` (and the documents' directories) turns exceptions or RTTI off (decision 0096), unless the line or the comment lines directly above it say `exceptions-off: <reason>`; comment lines are skipped (in `ci.sh deps`). Tests: `tools/tests/test_exception_flags.py`; mutations: `tools/tests/exception_flags_mutations.json` (9, all killed). |
| `tools/decisions.py check\|governs [--write]\|items NNNN\|number NNNN` | Decision records: `check` (in `ci.sh deps`, about 2 s) fails on a missing or stale `Governs:` line or a citation of an item a record does not number; `governs --write` fills the lines from the records' citations in code, CMake and docs; `items` lists a record's numbered sub-decisions; `number` numbers new ones. Tests: `tools/tests/test_decisions.py`. |
| `tools/check-deps/docs_check.py [rows] [links] [paths] [ticks]`, `--prune` | The documents, with no build tree (in `ci.sh deps`, under a second): every component directory has a row in its parent README; relative links and their `#anchors` resolve; repository paths in code spans exist (from the root, the file, or for `tests/`, `examples/`, `benchmarks/` some component; ratchet: `check-deps/missing-paths.json`, which `--prune` shrinks; reviews, self-reviews and `plan/history.md` exempt); no ticked plan item says `partial:` or `untested`. Tests: `tools/tests/test_docs_check.py`; mutations: `tools/tests/docs_check_mutations.json` (21, all killed). |
| `tools/interim.py [ITEM]`, `variants` | Interim sentences, true only until a phase 13j item lands: each carries the fixed marker `until 13j's E<n>`, and the item's commit lists its own (`tools/interim.py E6`) and rewrites them. `variants` lists interim wording that misses the marker (an item named after "until", "once" or "before" in another spelling) and exits 1. Tests: `tools/tests/test_interim.py`; mutations: `tools/tests/interim_mutations.json` (9, all killed). |
| `tools/indexes.py check\|write [reviews\|compliance\|decisions]`, `open REPORT`, `diff REV` | The generated indexes (`plan/reviews/README.md`, the compliance and decision indexes), between `<!-- generated by tools/indexes.py -->` markers; `check` (in `ci.sh deps`) fails when one is stale. Review rows come from each report's `Index:` line and the plan's checkbox items; `open` lists a report's ids with their state; `diff REV` prints only the ids whose state (a place, `not cited`, `fixed`) at commit REV differs from the working tree's, one line each (about 4 s). Tests: `tools/tests/test_indexes.py`; mutations: `tools/tests/indexes_mutations.json` (21, all killed). |
| `tools/plan.py left [PHASE...] [--milestone M] [--depth N] [--ids]`, `check`, `write`, `resolve`, `find "FIRST LINE"`, `move "FIRST LINE" --to PHASE --section HEADING [--write]` | What is left in the plan: `left` lists each open phase file's open items, one line each, in the status table's order, with counts (open items, open sub-items, ticked); `write` regenerates `PLAN.md`'s "What's left" section (markers shared with `indexes.py` in `tools/generated_block.py`); `resolve`, in a merge that conflicted there, takes the first side, regenerates the section and stages `PLAN.md` (also when `PLAN.md` is still unmerged but holds no markers, a `write` having run first), and refuses (changing nothing) when a conflict lies elsewhere in `PLAN.md` or a plan file is still unmerged; `check` (in `ci.sh deps`) fails when the section is stale or a phase file in `plan/` has no open item, and notes a "Not started" status row over ticked items. `find` prints each item whose first line holds the text (phase files, `upkeep.md`, `tools.md`; `--done` adds `done/` and `adhoc/`): file, line, tick, phase, section, open sub-items and its parents. `move` moves one item and its subtree word for word to the end of a section, under `- From phase N, <old parent>:` (`--label`, `--under PARENT`), checks the lines moved as a multiset, and refuses a move that changes a review id between fixed, placed and not cited; a dry run unless `--write` (about 4 s: it reads the review states twice). Tests: `tools/tests/test_plan.py`, `tools/tests/test_plan_move.py`, `tools/tests/test_plan_resolve.py`; mutations: `tools/tests/plan_mutations.json` (37, all killed), `tools/tests/plan_move_mutations.json` (33: 32 killed, 1 expected survivor). |
| `tools/font/gen_font.py`, `--check`, `--preview OUT.png [--scale N] [--text FILE]` | The text grid's font (decision 0108, item 27): parses `libraries/media/text-grid/font/vtr-8x16.txt` (a `U+XXXX` label, 16 rows of 8 `#`/`.` per glyph), refuses a malformed label or row, a short glyph, a duplicate, a non-scalar code point and a missing glyph of the required set (every problem with its line), and writes `libraries/media/text-grid/include/vtr/text_grid/font_8x16.hpp` (glyphs in code point order, one byte per row, bit 7 leftmost). `--check` (in `ci.sh deps`) fails when the header is stale; `--preview` draws a status line, log lines and every glyph as a PNG for review. Tests: `tools/tests/test_gen_font.py`; mutations: `tools/tests/gen_font_mutations.json` (25, all killed). |
| `tools/readme_image.py sources`, `measure [--build] [--elf ELF] [--efi EFI] [--map MAP] [--check] [--date D]`, `layout [--elf ELF] [--efi EFI]` | The hello-web showcase (`showcases/hello-web.md`) and the root README's teaser of it. `sources` (in `ci.sh deps`): the showcase's first `cpp` block is `examples/hello-web/hello.cpp` byte for byte and its first `cmake` block that directory's `vtr_app(NAME hello_web ...)` call, naming the first differing line; the README's first `cpp` block is an excerpt, each line a line of hello.cpp in its order, naming the first that is not. `measure`: the kvm-x86_64 image's `.efi` size, the ELF's `.text`, `.rodata`, `.data` and `.bss`, and its code symbols' sizes by part (each name demangled by `llvm-cxxfilt-20`, or read from its mangling when that fails, and matched against `tools/readme_image_parts.json`'s regexes in order; an empty one takes the rest; a name no other regex takes, a function in an anonymous namespace or a static initializer, is placed by its object's library from the lld link map, `hello_web.map` beside the ELF or `--map`: an object of `libvtr_NAME.a` counts as `vtr::NAME`), written between the showcase's generated markers with the date and compiler, and the image's size between the README's, linking to the table; `--check` writes nothing and exits 1 on drift in either (comparing at the showcase block's own date), `--build` builds `hello_web` first. The last row, headers and alignment, takes what the other rows leave and must lie between 0 and `HEADERS_BOUND` (6,000 bytes; 2.6 KB on 2026-12-15), or `measure` exits 1 writing nothing: a new linker section no row counts fails there instead of hiding. `layout` prints each PE section of the `.efi` (address, size, file offset and size) with the ELF's loaded sections inside it, marking those no row counts, and the file's header, padding and uncounted bytes. Tests: `tools/tests/test_readme_image.py` (an object compiled with clang++-20, and an image linked with ld.lld-20 from an archive, in a fixture tree; ELF and PE section tables built in the test); mutations: `tools/tests/readme_image_mutations.json` (94, all killed). |
| `tools/perf/lock.py run [--max-load L] [--wait S] -- CMD`, `status [--watch N] [--timeout S]`, `wait PID [--every N] [--timeout S]` | The machine lock for measurements (`~/.cache/vtr/perf.lock`): `run` takes it and waits for a quiet machine; `status` names the holder, load and builds, and reads a note whose holder died or no longer holds the flock as `free (stale note: ...)`; `--watch N` prints one line every N seconds until the lock is free; `wait PID` returns when a queued or running measurement exits, a line every N seconds meanwhile (75 at the timeout). Tests: `tools/tests/test_perf_lock.py`; mutations: `tools/tests/perf_lock_mutations.json` (9, all killed). |
| `tools/bench/collect.py [--runs N] [NAME\|PATH...]`, `--ab A B` | Micro-benchmark numbers under the machine lock: runs each `*_bench` binary (names under `build/PRESET/vtr`, or paths) N times, alternating between binaries, and prints the fastest ns/op per binary and benchmark as a markdown table with the machine and load; `--ab A B` prints A's and B's columns and B/A. Tests: `tools/tests/test_bench_collect.py`; mutations: `tools/tests/bench_collect_mutations.json` (11, all killed). |
| `tools/perf/insn.py BENCH_BINARY [--filter TEXT] [--iterations N] [--by-function K] [--base OTHER]` | Instructions per operation of each selected benchmark under callgrind, which the load does not change: the binary's harness runs exactly N iterations (`--iterations`, default 10,000) and once 0, and the difference over N is printed; `--by-function K` adds the K functions costing most per operation and a line for the rest, `--base` a second binary's count and the change in percent. About 2 s for `web_bench`'s router at 3,200 iterations. Tests: `tools/tests/test_insn.py` (a fixture benchmark compiled and measured; skipped without valgrind or clang++-20); mutations: `tools/tests/insn_mutations.json` (4, all killed). |
| `tools/perf/ab.py run NAME`, `diff A B`, `list` | Before/after end-to-end performance: runs `examples/web-app/tests/perf_test.py`, saves the results with commit and load in `build/perf/`, and prints one table of changes. |
| `tools/soak/summary.py [DIR]` | A soak run's serial log reduced to a screenful: gauges first/last/min/max with leak marks, trouble counters that grew, failures. |
| `tools/wait.py --file LOG --until REGEX`, `--pid PID`, `--match REGEX`, `--exists PATH` | Blocks until a log line, a process exit (`--match`: every process whose command line matches) or a file, and prints one status line. For jobs the harness does not report on; replaces `sleep; cat`. One call waits at most `--cap` seconds (100, under the Bash tool's 120 s limit), then prints `[waiting]` with the command that resumes from where it stopped and exits 3; `--cap 0` in a background or longer-timeout call. Tests: `python3 -m unittest discover -s tools/tests -p test_wait.py`; mutations: `tools/mutate.py --spec tools/tests/wait_mutations.json` (eleven, all killed, 55 s: each test bounds its wait by a small `--timeout`, and the oracle stops at the first failure). The `--match` tests act on wait.py's `[wait]` line, not on a timer, so a loaded machine cannot reorder a kill and the process scan. |
| `tools/hooks/no_shell_edits.py` | Claude Code `PreToolUse` hook (registered in `.claude/settings.json`): refuses Bash commands that edit files of a vtr checkout outside its `build/` (`sed -i`, redirects into sources, inline Python writers), resolving paths against the command's directory; scratch files elsewhere are allowed. `--self-test` checks its patterns. |
| `tools/hooks/no_conflict_markers.py` | `PreToolUse` hook: refuses a `git commit` (or `rebase`/`merge --continue`) that would record merge conflict markers (`git diff --check`). `--self-test` checks its patterns. |
| `tools/check.py lint [--fix] [--all] [--base REF] [--changed [REV]] [FILE ...]` | clang-format and clang-tidy on changed files (tidy covers every `.cpp` of a library whose header changed); with `--base`, the files changed since REF (CI's `lint` job); with `--changed`, what the branch changed since its merge base with REV (main by default), committed or not. Also the source checks of `tools/lint/source_lint.py` on the changed C++ and CMake files, which fail it (with `--format-only` too), and `mutate.py --check-spec` on the mutation specs the change touches (a changed spec, or one with an entry quoting a changed file), so a moved `from` fails here rather than at the mutation run; and `tools/lint/py_lint.py` on the changed `.py` files. When the format step fails, each line over the limit in a `//` comment paragraph that `rewrap.py` shortens is named with its `tools/lint/rewrap.py FILE LINE`; `--fix` refills those paragraphs with `rewrap.py` before it runs clang-format, which would break such a comment unevenly (it does not touch `.py` files). Tests: `tools/tests/test_check_lint.py`, `tools/tests/test_check_plan.py`; mutations: `tools/tests/check_mutations.json`. |
| `tools/lint/py_lint.py FILE ...`, `--changed [REV]` | The Python checks of `check.py lint` (no third-party linter): a file compiles, imports nothing it does not use (a `noqa` line, `__future__`, `__init__.py` and names in a string such as `__all__` left out), and keeps its lines at most 100 characters: with `--changed` (and in `check.py lint`) only the lines added since REV's merge base, since the tree held 347 longer lines when it came; a file named is checked whole. A long line in a docstring or `#` comment paragraph that `rewrap.py` shortens is reported with `; refill it: tools/lint/rewrap.py FILE LINE`. Tests: `tools/tests/test_py_lint.py`; mutations: `tools/tests/py_lint_mutations.json`. |
| `tools/lint/rewrap.py FILE LINE [LINE...]`, `--check FILE...`, `--fix FILE...`, `--width N`, `--selftest-tree [--changed] [ROOT]` | Rewraps the paragraph holding LINE, in place: a Python docstring or `#` comment block, a C or C++ `//` comment block, or a Markdown paragraph or list item, filled to the limit (100 for Python, from `py_lint.py`; 100 for C and C++, from `.clang-format`; 90 for Markdown, the width the tree wraps at, which no check bounds). Keeps indentation, list markers and hanging indents; never breaks a backticked span or starts a line with a marker, so a second run changes nothing. Never touches code, a comment after code, an indented block (a usage table, an example), a doctest, a `noqa`/`NOLINT` line, or Markdown's fences, tables, headings, quotes, HTML and front matter. `--check` lists the paragraphs with a line over the limit that a rewrap shortens (exit 1); `--fix` rewraps them. `--selftest-tree` refills every paragraph of every tracked `.py`, `.md`, C and C++ file in memory, writing nothing, and prints each paragraph that loses, adds or reorders a word, stops Python parsing, or changes on a second refill (exit 1); a manual step after any change to the tool (2,846 files: 21 s at a load of 11, 55 s at 16; too slow for `ci.sh deps`). `--selftest-tree --changed` sweeps only the files changed since the merge base of main and HEAD (committed, staged or not; untracked and deleted files left out; exit 2 with no main): `ci.sh deps` runs it when the checkout has a main (the last 25 merged branches' files took 0.01 to 4.7 s at a load of 12 to 14). Tests: `tools/tests/test_rewrap.py` (the sweep on a git tree of its own), fixtures `tools/tests/rewrap/` (X.in at width 60 is X.out); mutations: `tools/tests/rewrap_mutations.json`. |
| `tools/lint/source_lint.py [--checks A,B] FILE ...`, `--all`, `--prune`, `--record`, `--coverage [SUBSTR]` | The source checks of `check.py lint`, a text scan with no build (one file in about 0.2 s; the tree in seconds, in `ci.sh deps` with `--all`): `size` (the size rule), `history` (review ids, phases and project dates in comments, test names and CMake comments), `header-comment` and `type-comment` (public API comments), `header-bodies` (a public header over 400 non-blank lines, half in bodies), `stranded-comment` (a function's comment left above a type), `short-name` and `out-name` (names and outputs, `.claude/rules/code.md`), `heavy-include` (`<memory>`, `<chrono>`, `<thread>` and the stream headers in a header under `include/`), `find-python` (a `find_package(Python3)` outside `cmake/vtr.cmake`), `noreturn-nothrow` (a function of `libraries/core/unwind` or `cxxabi` both `[[noreturn]]` and `noexcept`; one no exception leaves is marked `// NOLINT(noreturn-nothrow)`), `fixed-pool` (`fixed_buffer_pool` in a composition's code under `platforms/` or `examples/`, outside simulations and tests: decision 0113 item 7), `await-operand` (an operand joined after a `co_await` by `&&`, `\|\|`, `?:` or a comma, or a `co_await` beside `&&` or `\|\|` in a loop condition: GCC 13 and 14 miscompile both, `research/gcc-coawait-operands.md`). Each holds its backlog in `tools/lint/ratchet.json` (the size rule in `tools/size/exceptions.json`), which only shrinks: a new finding fails, and so does an entry no longer found (`--prune` drops them). Each failure prints file and line, each failing check one remedy with an example. `--coverage` reports public API comment coverage per component. Tests: `tools/tests/test_source_lint.py`; mutations: `tools/tests/source_lint_mutations.json` (104 entries). `--record --checks A` records a new check's backlog, refused once the check has entries. `--record [--checks A,B] FILE...` sets those files' entries to what the checks find now and prints each change as `ratchet_diff.py` does: for entries a move or merge left out, never to hold a new finding. |
| `tools/lint/backlog.py [CHECK...] [--rev REV]` | Counts every ratcheted backlog, one line per check with its findings and the files, headers or components holding them: `tools/lint/ratchet.json` (source checks), `tools/size/exceptions.json` (`size`), `tools/check-release/ratchet.json` (README scans), `tools/check-deps/unlabelled-tests.json` (`unlabelled-tests`: ctest tests naming no build target, per preset). A plan cites it instead of a count (`.claude/rules/plan.md`). Tests: `tools/tests/test_backlog.py`; mutations: `tools/tests/backlog_mutations.json` (9, all killed). |
| `tools/lint/ratchet_diff.py [--base REV] [--head REV]`, `--files OLD NEW` | What changed in `tools/lint/ratchet.json` (default: main to the working tree), counting repeated items, so an item dropped once of two shows; header-bodies counts as `old -> new`. One line per change, then the totals. Tests: `tools/tests/test_ratchet_diff.py`; mutations: `tools/tests/ratchet_diff_mutations.json` (13, all killed, with `source_lint.py --record FILE`'s). |
| `tools/size/size_check.py [FILE ...]`, `--prune [--paths P...]`, `--record`, `--self-test` | The size rule's scanner and its own report: files over 1,000 lines (tests 1,500) and functions over 150, by a brace-matching scan (a `class` in a `template <...>` list does not make a head a class's); fails on an outlier not in `tools/size/exceptions.json`, one grown past its entry, or a stale entry; `--prune` drops and lowers entries, never adds, and with `--paths` touches only the entries of files under P (other workers' components keep theirs). Tests: `tools/tests/test_source_lint.py` (`Size`); mutations: `tools/tests/source_lint_mutations.json`. |
| `tools/lint/move_entries.py --from OLD --to NEW [NEW...] [--dry-run]` | After code moves from OLD to NEW (a header's bodies split into `detail/`), or to several files (each in turn takes what it yields, so an entry goes to the first that has its code): moves the `tools/lint/ratchet.json` items OLD no longer yields and NEW does, renames the `tools/size/exceptions.json` function entries the same way, and retargets each mutation entry whose `from` left OLD and is once in NEW (dedented, when the body left its class), keeping each spec's layout; then runs `mutate.py --check-spec` on the specs it changed. Moves only: never adds or raises an entry. Tests: `tools/tests/test_move_entries.py`; mutations: `tools/tests/move_entries_mutations.json` (22, all killed). |
| `tools/lint/split_header.py HEADER [--dry-run] [--keep-short N]` | The header split of `.claude/rules/headers.md`: moves a public header's bodies to `detail/<file>_impl.hpp` and includes it at the header's end. A member of a class template (or a member template) goes out of line without `inline`, its declaration and comment staying in the class; a namespace-scope function keeps its `inline` or `constexpr` and leaves its declaration and comment; an out-of-line member definition moves with its comment. Definitions drop default arguments, `static`, `virtual`, `explicit`, `override`, `final` and attributes; a return type naming a member type trails. Stays: a body of at most N lines (default 1), a member of a non-template class, a hidden friend. Refuses, naming the line and reason: `extern "C"`, an enclosing `#if`, a specialization's member, a leading requires-clause, a deduced return type or `auto` parameter, and a `constexpr` or deduced function the rest of the header uses. Then runs `move_entries.py` (with `--dry-run`, prints what it would move). Formatting is left to `check.py lint --fix --format-only`. Tests: `tools/tests/test_split_header.py` (the fixture compiles and runs the same before and after, g++-14); mutations: `tools/tests/split_header_mutations.json` (29, all killed). |
| `tools/coverage/coverage.py [--no-build] [--uncovered LIB] [--html DIR]` | Source-based coverage per library over the `linux-coverage` preset's tests and fuzz corpus replays; `--uncovered` lists line ranges. Results: `research/coverage.md`. |
| `tools/ci.sh TIER-OR-STAGE` | With no argument it prints its usage (the comment block at its top) and exits 2, starting nothing; `--help` prints it and passes. Three tiers (`tools/ci/run.py`): `inner <component>` (under 5 minutes: one module on linux-gcc), `outer` (under 20 minutes: format, deps, compliance, tidy, linux-gcc, linux-clang, TSan, FMA, kvm-x86_64) and `last-line` (under 60 minutes: also ASan, fuzz, every other preset, standalone, release, packages). Outer and last line run each unit (test per preset, file to format or tidy, library built alone, fuzz target) only when what it executes changed since it last passed (ledgers in `build/ci-state/`); work left at the deadline carries over. `tools/ci.sh status [tier]` lists what is left at this tree. With a stage name, that stage in full (the GitHub workflow's jobs); `build-test <preset>...` runs the tests the tiers select for each (`PRESETS` in `run.py`, through `run.py ctest`), and fails when that selection lists none; it stops at the first failed preset, or with `--keep-going` runs them all and ends with a line naming the failed ones. When every failure of a preset's run is a QEMU test's timeout, each such test runs again alone: one that passes is listed under the preset's `[ok]` as `load timeout (passed alone in N s): NAME`, one that fails alone fails the preset (tests `tools/tests/test_ci_labels.py`, `LoadTimeouts`; `tools/tests/test_ci_sh.py`, mutations `tools/tests/ci_sh_mutations.json`, 15, all killed; the `deps` tests run the stage with fake `python3` and `cmake`). One line per stage; logs in `build/ci-logs/` (`VTR_CI_LOGS` moves them). `VTR_CI_VERBOSE=1` streams the output. `.github/workflows/ci.yml` runs the stages on every push; `scheduled.yml` runs a fuzz campaign, the simulated week and the netem matrix nightly. |
| `tools/run.py APP [--host linux\|uefi-x86_64\|uefi-aarch64] [--port N] [--preset P] [--build-dir D] [--no-build] [--interface IF]` | Runs an application to try it: builds its target (`check.py build`), then starts it as a Linux process on port N (default 8080; `--interface`, default `lo`, is where it advertises over mDNS), or boots its UEFI image under QEMU (`kvm-x86_64` under KVM, `qemu-aarch64` under TCG) with host loopback port N forwarded to the guest's HTTP port over QEMU's user-mode network, whose DHCP server gives the image 10.0.2.15. No timeout; prints the URL, and Ctrl-C stops it. The applications are the entries of `tools/run_apps.json` (target, artifact file and Linux arguments per host). Tests: `tools/tests/test_run.py`, and `run_serve_uefi` boots the web app (`tools/tests/run_serve.py`); mutations: `tools/tests/run_mutations.json`. |
| `tools/netns/m1_lab.py` | Network debugging lab: a composition in a namespace with dnsmasq, optional packet capture, commands run against it, artifacts kept. |

Components:

- `check-deps/`: dependency-rule checker (`rules.json`), and the ratchet of includes of
  another component's `tests/`, `examples/`, `fuzz/` or `detail/`
  (`foreign-includes.json`; tests `tools/tests/test_check_deps.py`, mutations
  `tools/tests/check_deps_mutations.json`, 8, all killed); `docs_check.py` (above).
  Every `tools/tests/test_*.py` runs in `ci.sh deps`.
- `registry.py`: cmake/registry.json for the Python tools, and each component's symbol
  namespaces from its headers and sources (`namespace_of`; a `testing/` header's
  namespace counts unless another component opens it outside its testing headers), the
  footprint gates' forbid regexes; tests `tools/tests/test_registry.py`, mutations
  `tools/tests/registry_mutations.json`, 8, all killed.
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
  keeps the HAL's route), and `--max-text BYTES` the image's `.text` sections, or
  `--max-text REGEX=BYTES` the code symbols a pattern matches (nm types t, T, w, W), so a
  gate fails when a program grows, not only when it links a forbidden name.
  `--no-larger REGEX REFERENCE` holds the matching symbols to a reference's size, a name
  listed twice counted once (`core_raise_footprint`: `vtr::raise` against a copy of its
  throw, on an object file, on every preset without a number per compiler).
  `footprint.py diff A B --symbols [--top N] [--ignore REGEX] [--same] [--all]` is the per-symbol
  size delta of two builds of one program: names demangled and template argument lists
  folded (`checker<...>::scan` is `checker<>::scan`, its instantiations summed), a line
  of section sizes (`.text`, `.rodata`, `.data`, `.bss`, each with its subsections:
  before, after and the delta), the totals, then the N largest changes; a change of zero
  bytes (only a count differs: size-0 `GCC_except_tableN` labels renamed) is counted in a
  closing line, not listed, unless `--all`; `--same` exits 1 when any name's size or count
  differs, those included, the check of a header split (`.claude/rules/headers.md`). `footprint.py diff
  --symbols --base REV TARGET [-p PRESET] [--workdir DIR]` builds TARGET (default preset
  linux-clang) at REV in a git worktree and build directory of its own under DIR (the
  system temporary directory by default; pass the scratchpad; made if missing), removed
  after, and here,
  and compares the two; it exits 2 when a build fails. It builds: the base build is cold,
  a medium-load step, so count it as one of the two build-heavy jobs. `footprint.py probe
  BINARY REGEX... [--top N]` shows, per pattern, what it matches in an existing image or
  object as `check`'s patterns search (demangled names): the count, their bytes (and of
  code), the N largest; it exits 1 when one matches nothing (a `--require` or a limit on
  it would be vacuous), and builds nothing: run it before writing a gate. Tests
  `tools/tests/test_footprint.py` (`BaseDiff` mocks git, check.py and ninja), mutations
  `tools/tests/footprint_mutations.json`, 66, all killed. `propagating_saves.py IMAGE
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
  (`cxx.py`) and their ratchet (`ratchet.json`); `rewrap.py`, which rewraps comments,
  docstrings and Markdown to the line limit.
- `image-builder/`: ELF to PE/COFF conversion and the FAT ESP image; `trace_names.py`,
  the embedded name table (`TRACE_NAMES`, decision 0107 item 10) that `elf2efi.py`
  appends to an image referring to `__trace_names` (`--max-bytes N` is an image's size
  gate), and `--append PROGRAM` to a hosted executable's file (CMake's
  `vtr_trace_names`); tests `tools/tests/test_trace_names.py`, mutations
  `tools/tests/trace_names_mutations.json` (50 entries, one expected survivor).
  The size-only caller uses
  `trace_names.py IMAGE --check-size --max-bytes N`: it generates the same table in
  memory, prints its counts and size, and exits 1 over budget or on unreadable input.
  This mode writes nothing; OUT or a missing cap is a usage error (exit 2). Ordinary
  `IMAGE OUT [--max-bytes N]` still writes OUT, including when over budget.
- `symbolize/`: `symbolize.py ELF [LOG...] [--expect REGEX] [-- COMMAND...]` names a
  panic's, a serial log's or an error page's frames (`#N 0x...`) with function, file and
  line from the image's ELF (llvm-symbolizer-20), placed by the log's `image: build ID at
  0xSTART` line and refused when the build id is another's; `vtr_qemu_test(...
  SYMBOLIZED regex...)` runs a QEMU test through it. Tests
  `tools/tests/test_symbolize.py`, mutations `tools/tests/symbolize_mutations.json`, 9,
  all killed.
- `netns/`: unprivileged network namespace helpers (`netns.py`), the dnsmasq
  `nosetgroups` shim, `run_in_netns.py` and the lab. `tcp_control.py` uses tcpdump for
  bounded TCP control metadata without application payload in Linux HTTPS scenarios;
  `tests/test_tcp_control.py` covers its readiness, retention and process ownership;
  mutations are in `tests/tcp_control_mutations.json`.
- `screenshots/`: the README's screenshots of hello-web (`screenshots.py`, its usage says
  how to retake them): takes the measurement lock (`perf/lock.py`; refuses a machine that
  is not quiet, `--unlocked` takes a draft, captioned as one), boots the image in the lab,
  drives HTTP/1.1 and HTTP/2 traffic (`h2.py`, a minimal HTTP/2 client), takes the QEMU
  display with QMP's `screendump`, renders `/fail`'s and `/fail/plain`'s pages in a
  headless browser, loads the dashboard (`/`) live in headless Chromium over its DevTools
  pipe (`cdp.py`, standard library only: waits until the page's script has filled each
  panel, drives requests the server panel and the log then show, and fails on any script
  exception, console error or failed request), and writes them under
  `examples/hello-web/docs/` through `png.py`
  (indexed when it can be, then the first PNG optimizer found: oxipng, zopflipng, optipng;
  none refuses). Dev tools (decision 0111): oxipng from `cargo install --locked oxipng`
  (rustup's cargo; the binary lands in `~/.cargo/bin`, or with `--root ~/.local` in
  `~/.local/bin`, both searched), and Playwright's headless Chromium
  (`npx playwright install chromium` puts `chromium_headless_shell-*` in
  `~/.cache/ms-playwright`) or `firefox`. The event log's animation is written by `gif.py`
  (no GIF tool needed). HTTP starts after basic readiness and the first NTP clock
  adjustment; final capture still waits for genuine live ensemble refinement.
  Boot and background convergence play at 4x, driven HTTP at 2x.
  `capture-timing.json` records boot to first request, first response and ensemble
  readiness in real seconds, separately from encoded playback timing.
  Tests `tools/tests/test_screenshots.py`,
  `test_screenshots_png.py`, `test_screenshots_gif.py`, `test_screenshots_h2.py`,
  `test_screenshots_cdp.py` (against a stand-in browser, `fake_cdp_browser.py`) and
  `test_screenshots_dashboard.py` (the real page and scripts in headless Chromium against
  a local stand-in for the image; about 25 s) (fixtures, no QEMU), mutations
  `tools/tests/screenshots_mutations.json`, 139 entries: two expected survivors, the run's
  traffic start (recorded only under QEMU) and the dashboard's wait on its log lines (the
  fixture's lines always come before the server panel's refresh, which is waited on too).
- [`test-runner/`](test-runner/README.md): boots images under QEMU and asserts on serial
  output (`qemu_run.py`: targets, flags, exit protocol).
- `testing/`, `bench/`: the in-tree test harness and benchmark harness.
- `tests/`: unit tests of the Python tools (`python3 -m unittest discover -s tools/tests`).

Outer tidy uses the native source profiles in `tools/tidy_profiles.py` and requires
their compile databases. It refreshes `build.ninja` before analysis and fingerprints
all compile variants, cross arguments and their union of recorded header dependencies.
A source outside the database requires explicit CTest ownership through a
`compiler-contract:<absolute-source-path>` label and that exact source argument in
every owning command. These compiler contract tests count separately from AST analysis;
each must have a current passed result in the Linux Clang test ledger, including its
component's transitive manifest dependencies and response files resolved in the test's
working directory. Refresh stale contracts
with `tools/ci.sh outer --only linux-clang,tidy`; `--only tidy` reports which contract
needs a current run. An unlabelled source or missing native profile fails coverage.
AST results preserve passed, failed and unfinished counts, failure diagnostics and log
paths alongside the compiler contract count; unchanged analysis reports a clean result.
Fixtures: `tools/tests/test_ci_tidy.py`; proofs: `tools/tests/ci_tidy_mutations.json`.
The cold GitHub checks job installs peers and cross toolchains; host setup also installs
Valgrind, whose development headers the full host test build requires. It runs Linux Clang
stage in its own checkout, then `tools/ci/prepare-tidy.py` configures the native profiles
from `tools/tidy_profiles.py` without building images. Separate steps stop Tidy after a
failed prerequisite. Linux Clang moved from the matrix to this job, avoiding a duplicate
full build. Fixtures: `tools/tests/test_github_tidy.py`; proofs:
`tools/tests/github_tidy_mutations.json`. These local fixtures do not establish a cold
GitHub runner pass.

The changed-file lint job also installs cross toolchains and configures every native
metadata profile before running its event-base selection. It retains native profile
mapping and header-consumer expansion. A separate bounded smoke check lints each of
the four native architectures' `machine.cpp` units, including on documentation pushes.
Cold fixtures run the production workflow and
`check.py` selection with real CMake/Ninja, fixture compilers and bounded installer/Tidy
executables, including prerequisite and analysis failures. Tests:
`tools/tests/test_github_lint.py`; proofs: `tools/tests/github_lint_mutations.json`.
These fixtures establish orchestration and selection; actual installed compiler versions,
native AST analysis and a cold GitHub pass require the pushed job's evidence.

All setup profiles install AArch64 C++ headers for the host assembly probes and
NumPy and SciPy. `tools/ci/check-python.cmake` repeats interpreter discovery and imports
the calibration dependencies in that executable, failing on an import error. This helper
requires standalone `cmake -P` use and rejects inclusion in the build directory graph.
Setup fetches the
complete decision 0048 HPACK corpus at commit
`8a1406e7d14bfcb6c046021f13cc15cfb162726d`; no corpus cache is restored. The NTPsec
extractor links the packaged multiarch library beside its Python wrapper, whose first
loader candidate is that location, and verifies an import before reporting success.
Its runtime libraries are installed alongside peers, preserving chrony. Fixtures:
`tools/tests/test_cold_prereqs.py`; proofs:
`tools/tests/cold_prereqs_mutations.json`.

The outer KVM job restores the same pinned QEMU cache as the nightly job and invokes
setup with `--qemu11`; host matrix jobs avoid that source build. Failed outer and checks
jobs upload complete `build/ci-logs/`, CTest LastTest logs and JUnit XML as diagnostics
artifacts, preserving assertion context omitted from terminal excerpts. Separate steps
still stop dependent validation on failure. Fixtures execute production setup with mock
installers and the production log capture with a failing child; GitHub artifact transfer
and real cloud provisioning remain cloud checks. Tests: `tools/tests/test_github_kvm.py`;
proofs: `tools/tests/github_kvm_mutations.json`.
Retrieve the run's `checks-diagnostics` or `outer-kvm-x86_64-diagnostics` artifact from
the Actions run page, or list IDs with GitHub `fetch_workflow_run_artifacts` and pass
the ID to `download_workflow_artifact` (repository `scalablecory/vtr`). The latter returns
a file reference to the full ZIP bytes. Inspect `ci-logs/ci-deps.log` for the original
unittest traceback, rather than inferring an assertion from the terminal summary.
Missing files after bootstrap failure are ignored; the failed prerequisite stays failed.

The custom-output build check accepts Ninja's `output`, `restat of output` and
`recorded mtime of` explanations for an output older than its input. The last form
uses the build log's timestamp, so a newer file on disk alone does not establish
that the command completed. The build fixtures cover these forms, command changes,
missing outputs and always-run dependencies through the build result.

## Validation scope

Full scope is the default. Use `tools/ci.sh outer --scope m5` and
`tools/ci.sh status outer --scope m5` for the authorized M5 selection. The same
option works with `last-line`, `status last-line`, and
`tools/ci.sh build-test --scope m5 linux-gcc`; the shared direct entry point is
`python3 tools/ci/run.py ctest linux-gcc --scope m5`. Inner does not accept M5 scope.

M5 substitutes the four scoped HTTPS registrations documented in
`examples/https/README.md`, preserving the original partition order and all other
preset filters. It reports `test-tls13-minerva` and `https_testssl_2: -U` as
NOT RUN, deferred to M6. Full scope selects the original registrations and excludes
the M5 variants. Neither selection establishes evidence for the other scope.

M5 ledgers, selection JSON, test lists and JUnit files live under
`build/ci-state/scope-m5/`; full scope uses `build/ci-state/`. Selection JSON records
the scope, actual selected test names and deferred invocations, without assigning
passing outcomes to exclusions. Logs use the corresponding `scope-m5` subdirectory.
Status reports currentness only for the named scope. M6's full diagnostic work remains
open in `plan/phase-12h-showcase-performance.md`; selecting M5 does not complete it.

## Build targets of script tests

Script tests with known build prerequisites can declare CTest labels such as
`build-target:contour_wav` (one label per target). `check.py test` builds those
targets and native test binaries, avoiding an unrelated whole-tree build for a
Python integration driver. Legacy QEMU/netns scripts without declarations retain
the whole-tree fallback. Regression checks:
`python3 -m unittest discover -s tools/tests -p test_check_targets.py -v`; mutations:
`tools/tests/check_mutations.json` (their CMake oracle is
`tools/tests/build_target_labels.py PRESET TEST=TARGET ...`, which with `--unlabelled`
lists the tests that have no label). A test that needs nothing built (a compile-only
refusal) carries `build-nothing` and runs with no build. `build_target_labels.py PRESET
--check [--prune]` (in `ci.sh deps`, on linux-gcc) fails on a test for which `check.py
test` would build the whole tree, unless `tools/check-deps/unlabelled-tests.json` holds
it, and on a held one that names its targets now (`--prune` drops those); tests:
`tools/tests/test_build_target_labels.py`; mutations:
`tools/tests/build_target_labels_mutations.json`.

In a fresh tree ctest gives no command for a test whose executable does not exist yet.
The test helpers of `cmake/vtr.cmake` label each test with its target, and for a
hand-written `add_test` of a target (the web app's `m1_sim_*`) `check.py` reads the
command from `CTestTestfile.cmake`, so a fresh tree builds the test's closure, not the
tree.
