# Build and test time

Why a worker's builds and tests take as long as they do, measured on the dev machine,
and what would cut them. Proposals are sized S/M/L with their expected saving; they are
proposed phase 13h items (F1 to F11), not plan items yet.

- **Observed:** 2026-12-13, main at `baabb5c7`. ccache 4.9.1, CMake 4.5.1, ninja 1.11.1,
  g++-14, clang++-20. 8 cores, shared by two build-heavy workers.
- **Sources:** `CMakePresets.json` (the base preset's launcher); `tools/check.py`
  (`test_build_targets`, `cmd_test`, `component_tests`, `cmd_gate`); `cmake/vtr.cmake`
  (`vtr_test`, line 211); the build trees on main (`build/<preset>/.ninja_log`,
  `.ninja_deps`, `rules.ninja`, `Testing/Temporary/CTestCostData.txt`); the self-reviews
  `plan/self-reviews/2026-12-13-13h-lan95xx-deadline.md` and `-13h-exemplars.md`.
- **Reproduced:** yes, in worktree `agent-a52ba262b5c31a85f`, one experiment at a time,
  at `-j2` or single compiles. The load (1-minute average) is given with each number.
  The scratch scripts are not kept: each measurement is the command given beside it.

## 1. What a full build costs

From the last build of each tree on main (`.ninja_log`, the latest duration of each
output; one 74 s regeneration logged for 237 outputs is counted once). Durations are wall
time per edge under the load of the day (about 20), so they overstate CPU time by roughly
the oversubscription; the shares are what matter.

| Preset | Compile | Module scan | Link | Objects |
|---|---|---|---|---|
| linux-gcc (Debug) | 10,588 s | 753 s | 297 s | 831 |
| linux-clang (RelWithDebInfo) | 6,141 s | 270 s | 232 s | 831 |
| linux-asan (Debug) | 6,062 s | 305 s | 803 s | 771 |

A full tree is 2,706 ninja edges on linux-gcc (`ninja -t commands all | wc -l`): 831
compiles, 831 scans, about 1,850 dyndep steps, 495 links, 237 regeneration outputs.
248 of the 830 compiles are sources built more than once with other definitions (tcp's
five sources 11 times for its variants, `examples/web-app/sim/` 8 times, crypto 6
times), which is the pay-for-use variants doing what they are for.

## 2. ccache: why worktrees miss

**Finding 1, the main cause: every linux-gcc compile is uncacheable.** CMake 3.28+
scans C++20-and-later sources for modules by default (`CMAKE_CXX_SCAN_FOR_MODULES`), so
the gcc compile rule (`rules.ninja`, `CXX_COMPILER__<target>_scanned_Debug`) adds
`-fmodules-ts -fmodule-mapper=<modmap> -fdeps-format=p1689r5`, and ccache 4.9.1 refuses
the command:

```
Compiler option -fmodules-ts is unsupported
Result: unsupported_compiler_option
```

That is every one of the five compiles of `ninja -j2 vtr/lan95xx/lan95xx_test` in a
fresh worktree (41 s, load 19.6 to 20.7; `CCACHE_LOGFILE`/`CCACHE_STATSLOG` set for the
call). The global counters agree: 18,667 "unsupported compiler option" calls of 152,002
(`ccache -s`, 14:18, load 26). No source in the tree is a module (`git grep` for
`export module`/`import` and `FILE_SET CXX_MODULES`: none), and decision 0005 says
"`-std=c++23`, no modules". The cortex-m and riscv32 toolchain files already set
`CMAKE_CXX_SCAN_FOR_MODULES OFF` (for another reason: GCC 16's `std` module); main's
`qemu-cortex-m` and `qemu-riscv32` trees still have the scanned rules only because they
were configured before that and only regenerated since (below). The hosted presets and
the clang cross presets scan.

With the module flags removed, the same compile is a direct-mode hit across checkouts:
a private cache (`CCACHE_DIR` in the scratchpad), `tcp_input.cpp` compiled first from
`/home/cory/src/vtr` and then from the worktree, each with `base_dir=` its own root and
`hash_dir=false`, gave miss, then direct hit, direct hit (14:44, load 23).

**Finding 2: clang presets do cache across worktrees.** `ninja -j2
vtr/lan95xx/lan95xx_test` on linux-clang in the worktree (24.7 s, load 15 to 12.7): the
two `vtr_testing` sources were direct hits from main's entries; the other three missed
because main's linux-clang tree was last built at 08:01 and `coro/task.hpp`,
`frame.hpp`, `sim/devices.hpp` and others changed at 12:23 (`df0e8211`). So `base_dir`,
`hash_dir=false` and absolute `-I` paths work as intended; `__FILE__` and
`source_location` do not get in the way (the hits prove the hashes match). No
`-ffile-prefix-map` is needed for hits; debug info then names the first checkout's paths,
which only matters for a debugger.

**Finding 3: the cache is warm only for what someone built.** 253 commits landed on main
between 08:00 and 14:20. A change to a core header invalidates most of the tree (section
4), and no one prebuilds main after a merge, so the first worker after a merge pays the
full price on each preset.

**Size and eviction.** 8.4 GiB in 22,400 files (`du`, `ccache -s`); the oldest entry is
from 2026-12-07, so nothing is being evicted under the launcher's `max_size=60G`. But
`ccache -s` shows the default limit of 5.0 GiB, because there is no
`~/.config/ccache/ccache.conf`: any ccache call without the launcher's settings (a
manual `ccache -c`, another project) would clean the shared cache down to 5 GiB. The
7,385 cleanups counted are from before the launcher gained `max_size` (2026-12-12,
`51ffc6b1`). Three of main's trees (linux-fuzz, qemu-cortex-m, qemu-riscv32) and
linux-coverage still have no launcher at all: configured before `51ffc6b1` and only
regenerated since, which keeps old cache variables (the case `check.py build` handles
only when regeneration fails).

**Other uncacheable calls:** "bad compiler arguments" (9,783) and "called for linking"
(3,137) were not traced to a source; the module scan steps (`-E ... -fdeps-file`) run
without the launcher at all, so they are never cached, 753 s of the linux-gcc build.

## 3. Why `check.py test X` builds the whole tree

`cmd_test` builds only the targets `test_build_targets` infers, and that infers a binary
test's target from the command ctest reports. **ctest's `--show-only=json-v1` omits
`command` for a test whose executable does not exist yet.** In a fresh build directory
every binary test therefore has no command, `test_build_targets` returns `None`, and
`cmd_test` builds the whole tree. Measured in the fresh worktree before any build:
`core_test` and `contour_model_test` had `command: None`; after `lan95xx_test` was built,
its command was present. That is the 2,706-target, 939 s build of the lan95xx self-review
and the 2,208 s linux-clang build of the exemplars self-review (a tree never built on
that preset). Once a binary exists, `ninja` builds only its closure: `lan95xx_test` is 18
edges, 5 compiles.

`component_tests` (used by `gate`) already handles a missing command by building
`vtr/<name>/all` first, which is small (`ninja -t inputs vtr/lan95xx/all`: 9 objects on
linux-clang). The gate's 1,841 s on linux-clang in the lan95xx review was not reproduced
here; with finding 1 its likely parts are the configure (section 6) and uncached gcc
compiles, but that is unconfirmed.

Script tests are a second source of whole-tree builds even in a built tree: on main,
linux-gcc has 200 tests whose command is a script or tool with no `build-target:` label
(footprint gates, refused-compile tests, valgrind, QEMU scripts), 10 labelled;
qemu-aarch64-kernel has 54 unlabelled of 55 and kvm-x86_64 41 of 42.

What a test needs is answerable without building: `ninja -t inputs <target>` lists its
closure (recursive in 1.11); `ninja -n` does not work in a fresh tree because the module
dyndep files do not exist yet (`loading '.../CXX.dd': No such file or directory`), one
more cost of scanning.

## 4. Headers

**Fan-out** (linux-gcc `.ninja_deps`, 811 objects, 231 headers per object on average):
`core/panic.hpp` 465 objects, `time/time.hpp` and `io/address.hpp` 410, `io/error.hpp`
398, `testing/testing.hpp` 305, `buffer/lease.hpp` 300, `coro/task.hpp` and `frame.hpp`
227. The share of the linux-gcc compile time that a header change in each component
invalidates (objects including any of its headers, summed `.ninja_log` durations):

| Component | Objects | Share of compile time |
|---|---|---|
| core/core | 554 | 73% |
| io/async-io | 413 | 60% |
| tools/testing | 305 | 46% |
| core/coro, core/allocators | 227, 235 | 43% |
| net/tcp | 246 | 33% |
| io/executor | 137 | 26% |
| security/crypto | 156 | 20% |
| net/http | 85 | 15% |
| hal/lan95xx | 14 | 3% |
| storage/fat | 4 | 2% |

**The heaviest single cost: `<memory>` in `coro/frame.hpp`.** In libstdc++ 14 at C++23,
`<memory>` pulls `unique_ptr.h` → `<ostream>` → `<format>`: 77,714 preprocessed lines
alone. `<memory>` with frame.hpp's other standard headers costs 2.8 s user (clang) and
2.4 s (gcc) against 0.7 and 0.55 s without it (`-fsyntax-only`, three runs each, load 17
to 19). `frame.hpp` uses only `std::allocator_arg_t` (also in `<tuple>` in libstdc++) and
`std::addressof` from it. `<format>` reaches 347 objects and `<ostream>` 347, although no
file includes `<format>`; the paths are `coro/frame.hpp` (227 objects),
`io/stream_util.hpp` (110), `sim/devices.hpp` (97), all with `<memory>`, and `<chrono>`
and `<thread>`, which pull `<ostream>` too. Compiling with a copy of `frame.hpp` without
`<memory>` placed first on the include path (CPU time, two runs each, load 17.6 to 24.9):

| Object | gcc with / without | clang with / without |
|---|---|---|
| `coro_test.cpp` | 5.31 / 3.40 s | 8.2 / 6.0 s |
| `lan95xx_test.cpp` | 10.8 / 8.7 s | 18.7 / 17.6 s |
| `tcp_input.cpp` (no frame.hpp) | 1.3 / 1.3 s | 2.0 / 1.95 s |

About 2 s per object on gcc, so 227 objects × 2 s ≈ 450 CPU-s per linux-gcc tree, more
once `stream_util.hpp` and `devices.hpp` drop it too, and the same on every other preset.

**Where clang spends its time** (`-ftime-trace`, six objects, load 10 to 15): header
parsing ("Source") is 1.1 to 8.0 s of 1.7 to 17.4 s, 35 to 85%; template instantiation
0.3 to 7 s, dominated by the standard library (`std::span`, `std::vector`,
`std::format` from the `<ostream>` chain, `std::optional`), not by coroutine templates:
the largest vtr instantiation seen was `vtr::lan95xx::device<>` at 0.23 s. The heavy
objects are the composition twins (`examples/web-app/sim/scenarios.cpp`: 17.4 s, 8.0 s
of it parsing `sim/twin.hpp` and `sim/host.hpp`) and driver tests
(`lan95xx_test.cpp` 15.4 s, 9.2 s of it optimizing at RelWithDebInfo). Coroutine-heavy
templates are not a measurable hot spot.

**Precompiled headers and unity builds.** Not measured. A PCH of the standard headers
would recover most of the parse share, but it fights the freestanding profiles (one PCH
per flag set and preset), ccache (needs `pch_defines,time_macros` sloppiness and
`-fpch-preprocess`), clang-tidy and the per-component standalone builds; removing the
accidental `<memory>`/`<ostream>`/`<format>` chain gets a good part of the same saving
with none of that. Unity builds would break the per-file ODR and `static` isolation the
tests rely on and defeat ccache on every edit. Neither is proposed now; F6 measures the
remainder after F4.

## 5. Tests

Durations below are ctest's running averages (`CTestCostData.txt`) on main, taken under
varying load; the totals are the sum of single-test times, not wall time.

| Preset | Tests | Sum | Over 30 s | Over 60 s |
|---|---|---|---|---|
| linux-gcc (Debug) | 812 | 5,061 s | 53 (2,991 s) | 14 |
| linux-clang (RelWithDebInfo) | 808 | 1,527 s | 7 (661 s) | 2 |
| linux-asan (Debug) | 794 | 18,106 s | 147 (16,780 s) | 91 |
| kvm-x86_64 | 43 | 577 s | 4 | 1 |

**The main cost is `-O0`.** The same tests on linux-gcc (Debug, `-O0`) and linux-clang
(`-O2 -g`): `m1_sim_week` 181 / 21 s, `m1_sim_exhausted` 127 / 14 s, `m1_sim_https` 74 /
6 s, `m1_sim_igb` 64 / 4 s, `gpsdo_test` 95 / 16 s, `crypto_ecdsa_test` 92 / 16 s,
`fat_test` 44 / 12 s; the twins are 10 to 23 times slower at `-O0`. Measured directly:
`m1_sim_igb` "clean link" took 5.10 s user on linux-gcc and 0.49 s on linux-clang
(14:24, load 15.8). The network tests that wait on real peers (`interop_linux_tap`,
`ntp_full_interop_chrony`, testssl, tlsfuzzer) are the same on both. ASan, also `-O0`,
is 3 to 8 times slower again (`crypto_ecdsa_test` 533 s, `m1_sim_https` 498 s,
`gpsdo_test` 376 s). `perf` is not allowed on this machine
(`perf_event_paranoid`), so the split inside the twins was not profiled.

**Tests over 30 s and what they spend it on:**
- The web-app twins (`m1_sim_*`, 30 tests over 30 s on linux-gcc): unoptimized
  coroutine and template code; 2 to 6 s each on linux-clang.
- `fat_test` (44 s gcc, 154 s asan, 80 s under qemu-aarch64): per case on linux-gcc at
  load 15, "crash consistency: a power cut at every write (FAT12, FAT16)" 22.7 s and
  "crash consistency on FAT32" 7.4 s are 30 of the 41 s; every other case is under 3.1 s.
- `gpsdo_test`, `gpsdo_ensemble_test`, `oscillator_test`, `clocksim_hat_loop_test`:
  numeric simulation at `-O0`; `gpsdo_hat_twin_test` already builds at `-O2` (74 s gcc,
  25 s clang); its 673 s ("7 minutes") is linux-aarch64 under qemu-user.
- `crypto_ecdsa_test`, `crypto_rsa_test`: bignum arithmetic at `-O0`.
- `sync_rings_test`: the 188 s and 344 s entries are stale (before the three shards);
  the shards now take 0 to 11 s on gcc, `_3` 261 s under qemu-aarch64.
- Real-peer tests (testssl, tlsfuzzer, chrony, TAP interop) wait on the peer; they are
  the same on every preset.

### 5a. The debug presets' levels, measured (F6)

F6 set linux-gcc to `-Og` and linux-asan and linux-tsan to `-O1`
(`CMAKE_CXX_FLAGS_DEBUG` in `CMakePresets.json`). Before and after, in one worktree on
the same sources (F10's split included), one run each, with the load (1-minute average)
at the start and end of each run; the other build-heavy worker was running throughout.
Sums are ctest's per-test times; wall is ctest's "Total Test time (real)".

| Run | Tests | Sum | Wall | Over 30 s | Over 60 s | Load |
|---|---|---|---|---|---|---|
| linux-gcc `-O0`, `ci.sh build-test` | 815 | 4,408 s | 619 s | 38 | 7 | 12.2 to 12.4 |
| linux-gcc `-Og`, `ci.sh build-test` | 816 | 1,226 s | 167 s | 9 | 1 | 7.7 to 13.6 |
| linux-asan `-O0`, the 36 heaviest | 36 | 2,902 s | 370 s | 33 | 24 | 6.5 to 12.2 |
| linux-asan `-O1`, the same 36 | 36 | 490 s | 64 s | 1 | 1 | 10.4 to 10.7 |
| linux-asan `-O1`, `ci.sh build-test` | 810 | 1,987 s | 265 s | 14 | 2 | 9.2 to 6.2 |
| linux-tsan `-O0`, the outer tier's eight TSan tests | 8 | 25 s | 16 s | 0 | 0 | 4.5 to 3.9 |
| linux-tsan `-O1`, the same eight, two runs | 8 | 55 s, 46 s | 17 s, 16 s | 0 | 0 | 16.0 to 15.2 |

- linux-gcc's test sum fell to 0.27 of `-O0`, over the half the item required, so the
  levels stand. The only test over a minute at `-Og` is `ntp_full_interop_chrony`
  (103 s), which waits on chrony and took 100 s (failed) at `-O0` too. The twins went
  from 30 to 85 s to 1 to 7 s (`m1_sim_rpi_3b_long` 85.0 to 4.8 s, `m1_sim_exhaustion`
  62.4 to 3.9 s), `http2_hpack_test` 50.8 to 2.0 s, `fmath_test` 41.7 to 4.2 s.
- The 36 heaviest ASan tests (by main's `CTestCostData`, those still registered, the
  shards of `crypto_ecdsa_test` and `crypto_rsa_test`, and both fat tests): sum 0.17 of
  `-O0`. The full suite was not run at `-O0` here: main's running averages give 18,106 s
  for 794 tests, taken under varying load, against 1,987 s for 810 at `-O1`. The two
  ASan tests over a minute at `-O1` are `gpsdo_test` (75 s) and `gpsdo_hat_twin_test`
  (72 s), both already at a per-target `-O2` (below), so unchanged by F6. `fat_test`
  fails under ASan at either level (a read past the checker's bitmap, in "chains and
  entries out of range never reach past the volume"), on main's source too.
- TSan: its wall time is `uring_test` (16 s, waiting on the ring) at either level, and
  `sync_rings_test`'s shards build at `-O2` in both runs, so the rise in their sum
  follows the load (4 against 16), not the level. The level changes too little of
  TSan's test time to measure here. `ci.sh build-test linux-tsan` selects `-L '^tsan$'`,
  a label no test carries, and ran no test ("No tests were found"); the numbers above
  use the outer tier's selection (`TSAN` in `tools/ci/run.py`).
- The six tests with a per-target `-O2` (`gpsdo_test`, `gpsdo_capture_test`,
  `gpsdo_ensemble_test`, `clocksim_hat_loop_test`, `sync_rings_test`,
  `gpsdo_hat_twin_test`) keep it: rebuilt without it at `-Og` they took 84.1, 53.4, 35.8,
  29.1, 6.3 and 28.7 s (load 21, the asan build running), against 17.4, 6.2, 7.3, 11.0,
  7.2 and 20.2 s at `-O2` right after (load 7 to 16). The numeric loops need `-O2`, not
  only `-Og`.
- Build cost: the full linux-asan build took 1,327 s wall and 128 CPU-minutes at `-O1`
  against 1,063 s and 62 CPU-minutes at `-O0` (both cold in ccache, load 10 to 16); the
  linux-gcc build at `-Og` took 1,220 s wall and 64 CPU-minutes, and linux-tsan's at
  `-O1` 1,288 s and 93 CPU-minutes (cold, load up to 20). `-O1` doubles ASan's
  compile CPU for a full tree; incremental rebuilds were not measured.
- New warnings: on linux-gcc at `-Og`, `-Wclobbered` in the test harness (a loop's
  locals live across `setjmp`; fixed by moving the `setjmp` into a function of its own)
  and `-Wunused-result` on `freopen` (glibc's `_FORTIFY_SOURCE`, which Ubuntu's GCC turns
  on only when optimizing; fixed by naming the result). None from clang at `-O1`.

## 6. Configure and regeneration

A configure of linux-gcc took 127.5 s (load 27 to 20) and a reconfigure 162 s wall,
47 s user (load 17 to 24). `--profiling-format=google-trace` shows 126.7 s of the 162 in
`execute_process`, all of it in `FindPython/Support.cmake`: `find_package(Python3)` is
called 126 times (once per directory scope from `cmake/vtr.cmake:305`, `vtr-native.cmake`,
the top level and `examples/contour-wav`), and each call re-runs the interpreter checks.
Every CMakeLists edit pays the same in the regeneration (74 s in linux-gcc's last log),
per preset, and a fresh worktree pays it once per preset before any compile.

## 7. Link time

Not link-bound. linux-gcc's 495 links sum to 297 s (median 0.5 s, largest
`netstack_ipv6_test` 2.3 s); linux-asan's 803 s (median 1.2 s, largest 10.3 s): 3% and
12% of those trees. lld is already used by the freestanding and aarch64 toolchains
(`cmake/toolchains/*-freestanding.cmake`, `aarch64-linux.cmake`), so `-fuse-ld=lld` on
the hosted presets needs no new tool and no decision record; at a typical 2 to 4 times
faster than BFD it would save about 150 to 200 s of gcc edge time and 400 to 600 s of
asan per full tree (not measured). mold would need a decision record and buys little
over lld at these sizes; not proposed.

## 8. Presets per kind of change, and sharing between them

Objects cannot be shared between linux-gcc, linux-clang, ASan and TSan: compiler, flags,
optimization level and instrumentation all differ. What can be cut is which targets each
builds. By kind of change:

| Change | Presets a worker needs |
|---|---|
| comments, README, plan | none (format only) |
| one leaf library or driver | linux-gcc and linux-clang for its own targets; linux-asan for its tests; the freestanding probe if portable |
| a core header (core, coro, async-io, allocators) | all of linux-gcc, linux-clang, linux-asan for the dependents (section 4), which is most of the tree |
| a composition or board | its twin on linux-gcc/clang, its image's preset |
| threads or atomics | linux-tsan, the TSAN list only |
| numeric code | linux-fma, the numeric list only |

**An inner tier scoped to changed components and their dependents** costs, from the
linux-gcc graph and cost data: for `hal/lan95xx`, 14 objects and 6 binaries, 36 tests
summing to 285 s (the rpi-3b twins included); for `storage/fat` 4 objects, 5 tests, 53 s;
for `net/http` 85 objects, 47 binaries, 202 tests, 2,987 s; for `core/coro` 227 objects,
174 binaries, 357 tests, 3,399 s of the tree's 4,394 s. A leaf component's dependents fit
the inner tier; a core component's dependents are the outer tier, and should be
reported as such rather than attempted inside 5 minutes.

## 9. Proposals

Sizes: S under a day, M one to three days, L more. Savings are per worker per preset
unless stated.

| Id | Proposal | Size | Expected saving |
|---|---|---|---|
| F1 | Set `CMAKE_CXX_SCAN_FOR_MODULES OFF` in `cmake/vtr.cmake` for every preset, as the cortex-m and riscv32 toolchains already do (decision 0005: no modules); reconfigure every tree | S | linux-gcc compiles become cacheable: a fresh worktree's linux-gcc build turns from all-miss (939 s) into mostly hits; plus the scan steps (753 s gcc, 270 s clang of edge time) and about 1,850 dyndep edges per tree; `ninja -n` works in fresh trees |
| F2 | `check.py test`: infer a binary test's target when ctest omits the command (or have `vtr_test`, `vtr_benchmark`, `vtr_example`, `vtr_fuzz` add a `build-target:` label themselves) | S | the 2,706-edge fresh-tree build drops to the test's closure (lan95xx_test: 18 edges, 41 s at -j2) |
| F3 | `build-target:` labels on the script tests (footprint gates, refused compiles, valgrind, QEMU scripts: 200 on linux-gcc, 54 of 55 on qemu-aarch64-kernel), and `check.py` refusing a whole-tree build for a named test unless asked | M | a QEMU test builds its image, not the preset (274 s in the lan95xx review) |
| F4 | Drop `<memory>` from `coro/frame.hpp`, `io/stream_util.hpp`, `sim/devices.hpp` (and `<chrono>`/`<thread>` from headers that need only a type) where a narrower header serves; a lint rule that refuses `<memory>`, `<ostream>`, `<iostream>`, `<format>`, `<chrono>` in library public headers without an entry in its exceptions | S | about 2 s CPU per object in about 250 objects: about 450 to 500 CPU-s per tree per preset |
| F5 | Find Python once at the top level (`find_package(Python3 ... GLOBAL)` guarded by `if(NOT TARGET Python3::Interpreter)`, or `Python3_EXECUTABLE` only) | S | configure and every regeneration from about 130 to 160 s to about 30 s, per preset |
| F6 | Optimize the hosted debug presets for test speed: linux-gcc and linux-asan at `-Og` (or `-O1`), or move the twins and numeric tests to an `-O2` per-target option as `gpsdo_hat_twin_test` does; measure first | M | the twins are 10 to 23 times slower at `-O0`; linux-gcc's test sum could fall from about 5,000 s toward clang's 1,500 s, ASan's 18,000 s by a similar factor; costs some debuggability, which is why it needs the owner |
| F7 | `-fuse-ld=lld` on the hosted presets (already a project tool) | S | about 150 to 200 s of gcc and 400 to 600 s of asan edge time per full tree (estimate) |
| F8 | A prebuild of main after each merge (the lead, at low priority: `nice ninja` for linux-gcc, linux-clang, linux-asan), so ccache holds main's state before workers start | S | the first worker after a core-header merge gets hits instead of a full build on each preset |
| F9 | `ccache.conf` with `max_size = 60G` in the user's config, documented beside the presets; reconfigure the trees with no launcher (linux-fuzz, qemu-cortex-m, qemu-riscv32, linux-coverage) | S | protects the shared cache from a 5 GiB cleanup; caches the three uncached trees |
| F10 | Split `fat_test`'s two crash-consistency cases (30 of its 41 s) into their own test or shard; and the rule in `tests.md` says at what load and preset the one-minute limit is measured | S | `fat_test` under a minute on linux-gcc and qemu-aarch64; the rule stops being ambiguous |
| F11 | `ci.sh inner COMPONENT --dependents`: the changed components' targets plus their dependents' tests, from `ninja -t inputs` and `.ninja_deps`, refusing (and naming the outer tier) when the closure exceeds the budget | M | gives leaf workers their dependents' tests in the inner tier (285 s for lan95xx); says up front when a core change belongs to the outer tier |

Not proposed: precompiled headers and unity builds (section 4), sharing objects between
presets (section 8), mold (section 7).

## 10. What was not measured

- Whether the remaining "bad compiler arguments" calls (9,783) are a cacheable class.
- A full-tree build with F1 applied, before and after, on a quiet machine: the expected
  hit rate is inferred from the isolated hit and from clang's behaviour.
- `-Og`'s debug quality in GDB (F6; its test times are section 5a), and lld's actual
  link times (F7).
- The gate's 1,841 s on linux-clang in the lan95xx review (section 3).
