# Tools: M. CMake helpers, test labels and cmake_tests.py

## M. CMake helpers, test labels and cmake_tests.py

*1 done: [in full](../done/tools.md).*

- [ ] **M1.** Every test names what `check.py test` builds: the tests the ratchet holds
  labelled (`tools/lint/backlog.py unlabelled-tests`: footprint gates, the web app's Linux
  and interop scripts, ntp's interop, tcp's differential) and
  `tools/check-deps/unlabelled-tests.json` emptied, by a `vtr_footprint_check` CMake
  helper that labels its test, footprint-gate tests carrying `build-target:` labels; and
  the label check moved into `tools/check-deps/`. (From the request bodies stream
  self-review, 2026-12-15; also build-target labels, 2026-12-15; 12g display,
  2026-12-15.)
- [ ] **M2.** A `vtr_compile_fail` helper in `cmake/vtr.cmake` that gives a
  must-not-compile test its build-target label, its include directories and its DEPS, so
  `*_refused` include lists are not written by hand (`hello_web_events_refused`'s
  response file is the pattern). (From the 12g log self-review, 2026-12-15: the
  unlabelled `log_refused_*` made `check.py test` build 838 steps; also charconv,
  2026-12-15.)
- [ ] **M3.** `cmake/vtr.cmake`'s functions refuse arguments they cannot place, and a
  target without `SOURCES`. (From the Windows PC's StorVSC, heap round 2 and over-aligned
  frames notes, 2026-12-22.)
- [ ] **M4.** A build directory notices a changed toolchain file in every path, not only
  `check.py`'s (which reconfigures since 586fd51c4): `cmake/vtr.cmake` records a hash of
  the toolchain file and fails configure, naming `--fresh`, when it differs. (From the RP1
  endpoint worker, 2026-12-13: after 13j E2 changed the freestanding toolchains, about 20
  `*_unwind_tables` tests failed in a stale tree.)
- [ ] **M5.** `cmake_tests` supports loop control or refuses unsupported semantic
  commands explicitly: its silent `continue()` omission added 28 nonexistent hosted checks
  on each freestanding profile. Compare discovered registration against configured hosted
  and freestanding profiles. (From the M5 TAP/holes self-review, 2026-12-20.)
- [ ] **M6.** `tools/cmake_tests.py` reads `string(LENGTH)`, or `mutate.py` names what it
  cannot read. (From the 12g dashboard self-review, 2026-12-17.)
- [ ] **M7.** `tools/cmake_tests.py --diff REV`: the ctest names a CMake change added or
  removed. (From the 12d Intel NICs self-review, 2026-12-14.)
- [ ] **M8.** A test that `compliance.py` and `cmake_tests.py` read the same set of ctest
  names (compliance missed tests in `.cmake` files). (From the 12d web-app router
  self-review, 2026-12-14.)
- [ ] **M9.** `check.py lister TEST`: the deps lister compared with ctest for one test,
  without a gate, and `.claude/rules/cmake.md` listing the CMake variables the lister
  understands (the lead's file). (From the http frames self-review, 2026-12-13.)
- [ ] **M10.** Each toolchain file sets a `VTR_ALLOC_MAX_CPUS` CMake variable, so the
  cxxabi-state gate stops parsing `CMAKE_CXX_FLAGS`. (From the 13j E6 self-review,
  2026-12-14.)
- [ ] **M12.** `cmake_tests.py`'s stale-tree check (`ctest_stale`) reads only timestamps,
  so a preset configured with an option value other than its preset's (linux-clang with
  `VTR_ASYNC_FRAMES=OFF` where the preset says ON) compares as current and `ci.sh deps`
  fails on the tests the preset adds (`coro_off_*`). Compare the cached option values with
  the preset's and name the one that differs. (From the live-waits self-review,
  2026-12-28.)

Done:

- [x] M11. cmake_tests.py sets CMAKE_CROSSCOMPILING as CMake does, when the toolchain file names the... (done: plan/done/tools.md)
  - [ ] The comparison with ctest still covers only the presets that are configured in the
    tree: a preset nobody has configured can disagree unseen. All eleven agreed on
    2026-12-23.
- [x] `cmake_tests.py` names the missing and duplicate tests when counts differ, and keeps
  empty list items as CMake does (2026-12-14).
  - [ ] `web_refused_expect`'s item 0 (`"compiles"`, a workaround) may now be `""`, with
    its comment.
- [ ] **M60.** A test with `REFUSES_NTH` compiles the sources of every library below it
  into itself, so weak definitions meet strong ones: `throw-trace`'s `uncaught.cpp`
  replaces `coro`'s `escaped_detached`, and on Windows `web`'s `error_page.cpp` does not
  link. `libraries/net/web-server/CMakeLists.txt` filters both out by hand for
  `web_server_memory_test`. Wanted: `_vtr_refuses_nth` in `cmake/vtr.cmake` leaves such
  sources in their libraries. (From the Windows PC's `web::serve` worker, 2026-12-26.)
- [ ] **M-new.** A `vtr_refused(NAME SOURCE DEPS EXPECT...)` helper in `cmake/vtr.cmake`
  that registers compile-fail tests with their include directories from a target, through
  a response file as `hello_web_events_refused` does. Today `web`, `web-json` and `json`
  list the directories by hand, and `web_json_refused_*` failed on main from the commit
  that gave `json` a dependency (`members`) until somebody ran them. Wanted too: `ci.sh
  deps` refuses a list by hand. (From the shop's worker, 2026-12-29.)
