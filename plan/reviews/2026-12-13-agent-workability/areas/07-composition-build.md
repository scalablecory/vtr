# Composition roots and build system: agent-workability notes

Checkout: `/home/cory/.worktrees/vtr/agent-workability` at 730e3108. Paths below are relative to it.

## Coverage

Read in full: `cmake/vtr.cmake`, `cmake/vtr-native.cmake`, `cmake/registry.json`, `cmake/README.md`,
`cmake/toolchains/aarch64-kernel.cmake`, `cmake/toolchains/x86_64-freestanding.cmake`, `CMakeLists.txt`,
`CMakePresets.json` (parsed), `platforms/README.md`, `examples/README.md`, `tests/README.md`,
`benchmarks/README.md`, `examples/web-app/CMakeLists.txt`, `examples/web-app/README.md`,
`examples/web-app/{uefi.cpp,kernel.cpp,linux_tap.cpp,rpi_app.hpp,native.hpp}`,
`examples/web-app/sim/{host.hpp,board_nic.hpp,env.hpp,env.cpp}`,
`platforms/x86_64-uefi/include/vtr/platform/platform.hpp`,
`platforms/aarch64-kernel/include/vtr/platform/platform.hpp`, `platforms/rpi-3b/CMakeLists.txt`,
`platforms/rp2350-gpsdo-hat/CMakeLists.txt`.

Read in part: `examples/web-app/app.hpp` (1-150), `rpi.cpp` (1-130), `sim/twin.hpp` (1-45, header),
`tests/m1_test.py` (1-50, 316-445), `tests/interop_test.py` (150-162), `tools/test-runner/qemu_run.py`
(docstring, function list, argparse), `tools/registry.py` (1-60), `platforms/x86_64-uefi/CMakeLists.txt`
(1-70), `platforms/aarch64-kernel/CMakeLists.txt` (1-40), `platforms/uefi-common/src/runtime.cpp` (1-30),
`examples/multiqueue-{echo,http}/uefi.cpp` (the `app_main` openings), READMEs of `rpi-3b` and
`rp2350-gpsdo-hat` (first 30 lines), section headings of the platform READMEs.

Grep-level only: the other examples (`https`, `sntp-tool`, `reverse-proxy`, `multicore-http`,
`hosted-http-client`, `storage-demo`, `contour-wav`), `platforms/*/src/*.cpp`, `platforms/*/demo/*.cpp`,
`sim/{peers,scenarios,long_runs,https,rpi,board_gem,board_rpi}.*` (TEST_CASE names and pool lines).

Not opened: `tests/audio-model/*`, `tests/interoperability/tcp_differential.cpp`,
`benchmarks/compare/*`, `platforms/{mps2-an505,riscv32-virt,aarch64-uefi,rpi-zero-2w}` sources,
`https.hpp`, `bulk.hpp`, `report*.hpp`, `linux_sockets.cpp`, `perf_test.py`, `soak_test.py`, the riscv/cortex-m/aarch64
toolchain files. Nothing was built or run.

## Summary

The slice is two different things. The **platform headers and the twin's headers** are among the
best-oriented code I read: file-header comments that say what the file owns and what it leaves to
which other file, section banners, contracts on every platform function. The **M1 application's
wiring** is the opposite: nine-plus builds of one app are selected by 18 `VTR_WEB_APP_*` macros set
from three CMake files in three directories, the per-board entry files repeat about 150 lines each of
the same pools, `env` struct, console hooks and stack bring-up, and no file says in one table what
differs between the builds. The 575-line `examples/web-app/CMakeLists.txt` is the only index of
targets and tests, which is why it was read 44 times. The CMake helpers are small and readable but
documented only by their one-line comments; `vtr_library`'s `KIND` vocabulary and the registry's
component vocabulary are different and neither is explained. The top-level maps
(`platforms/README.md`, `examples/README.md`, `tests/README.md`, `cmake/README.md`,
`benchmarks/README.md`) are all stale or incomplete in ways I verified. The Python drivers work but
parse `sys.argv` by hand (a mistyped flag is silently ignored) and carry two copies of the x86-64
QEMU command line that `qemu_run.py` already builds.

## Findings

### 1. No single place says what differs between the builds of the M1 app (high)

Verified. The app is built as at least: `web_app_linux`, `web_app_tap`, `web_app_uefi` (virtio),
`web_app_uefi_e1000e`, `web_app_uefi_igb`, `web_app_kernel` (GEM), `web_app_rpi_3b`,
`web_app_rpi_zero_2w`, `web_app_rpi_3b_lan`, each with `_test` and some with `_tls`/`_tls_test`
variants, plus eight twins (`m1_sim`, `m1_sim_https`, `_e1000e`, `_igb`, `_gem`, `_rpi_3b`,
`_rpi_zero_2w`, `_rpi_3b_lan`). To learn the stack, driver, entropy source, pools, link-change path
and interrupt wiring of one of them an agent reads the entry `.cpp`, `native.hpp`, the CMake that
sets its macros, and 70 dense lines of README prose.

- `examples/web-app/README.md:19-70` describes the files as one bulleted paragraph each (the
  `kernel.cpp` bullet is 15 lines of run-on prose, README:27-41). The facts are there; they are not
  findable. The file is 405 lines with four `##` headings.
- The differences are real and scattered: `resp_pool` is 4096 everywhere but 8192 on the Pi
  (`rpi_app.hpp:227`), `tx_pool` 256 vs 64 (`rpi_app.hpp:230`), `rx_pool` 384 (uefi, kernel), 128
  (`linux_tap.cpp:33`), 32 (`rpi_app.hpp:234`), 160+256 in the virtio twin (`sim/board_nic.hpp:119-122`);
  link changes come by MSI-X vector (`uefi.cpp:251`), a run-loop PHY poll (`kernel.cpp:275`), a
  run-loop record check (`rpi_app.hpp:112`); entropy is RDSEED/RNDR, `/chosen/rng-seed`,
  `getrandom`, or the seed.

Recommendation: a table at the top of `examples/web-app/README.md`, one row per build: target, entry
file, preset, CMake file that defines it, macros, NIC/driver, link-change path, entropy, pools that
differ from the default, twin, acceptance test. Move the long prose under per-build headings. A check
could compare the table's target column with `add_executable` names in the build manifest.

### 2. The same composition is defined in three CMake files with two naming schemes (high)

Verified. The M1 images are defined in `examples/web-app/CMakeLists.txt` (UEFI, GEM kernel, Linux,
all twins including the Pi twins), `platforms/rpi-3b/CMakeLists.txt:13-25` and
`platforms/rpi-zero-2w/CMakeLists.txt` (the Pi images, compiled from `${VTR_ROOT}/examples/web-app/rpi.cpp`).
The GEM kernel image is in the example's directory; the Pi kernel images are in `platforms/`. Names
differ accordingly: `m1_kernel_zcu102` / `m1_footprint_kernel` vs `m1_rpi_3b` / `rpi_3b_footprint`
(`platforms/rpi-3b/CMakeLists.txt:60,78`). An agent grepping `m1_footprint_` misses the Pi gates; one
editing `rpi_app.hpp` must know its image targets live under `platforms/`. `platforms/rpi-3b`
contains no code of the composition at all (one `sim_sd.cpp`), only CMake and a README.

Recommendation: pick one rule ("a board composition's targets are defined in `platforms/<board>/`"
or "all builds of an app are defined beside the app") and apply it to the GEM image too; name every
gate `m1_footprint_<build>` and every acceptance test `m1_<build>`.

### 3. Per-board entry files repeat 100 to 150 lines each (high)

Verified by reading `uefi.cpp`, `kernel.cpp`, `linux_tap.cpp`, `rpi_app.hpp`, `sim/board_nic.hpp`.
See the table under "Duplicated helpers". The repeated parts: the seven pool definitions, the `env`
struct's 14 accessors, the pool half of `report_counters`, `to_serial`, `ms`, `address_changed`,
`on_mdns_state`, `dump`/`dump_counters`, and the 25-line stack bring-up (`stack_config`,
`apply_native_config`, `attach_device`, `enable_reassembly`, three binds, the test listeners,
`join_group`, `notifying_dhcp_host`, `dhcp::config`, `report_address_loss`). `rpi_app.hpp` shows the
fix already exists in the tree: its header says the composition is shared by the image and its twin
"so that both run this code rather than two copies of it" (`rpi_app.hpp:1-3`). The UEFI and GEM
images did not get the same treatment: their twins (`sim/board_nic.hpp:114-126`,
`sim/board_gem.hpp:76-84`) re-declare the pools and `sim/env.hpp` re-declares the env. So a change to
"how every native composition brings up the stack" is five edits, and a console line the Python test
waits for (`link up`, `address ... at`, `ready:`) is printed from four files (`uefi.cpp:216,257`,
`kernel.cpp:135`, `rpi_app.hpp:122,259`; the GEM's link lines presumably from `gem_link.hpp`, not opened).

The cost is not only edit count. `uefi.cpp` has 50 preprocessor-conditional lines
(`rg -c "#if|#elif|#else|#endif" examples/web-app/uefi.cpp`), selecting between three NICs, test
services, TLS, TLS-test and throwaway credentials inside one 170-line `app_main`
(`uefi.cpp:281-447`); the three `static env e{...}` initializers at `uefi.cpp:435-439` must match the
conditional member order at `uefi.cpp:105-130`.

Recommendation: generalize `web_app::rpi::composition` into a `native_composition<Nic, LinkWatch,
Extra>` in one header (pools with per-board size parameters, env, bring-up, console hooks), used by
`uefi.cpp`, `kernel.cpp`, `linux_tap.cpp` and the twins; leave device discovery and interrupt binding
in the entry file. Split `uefi.cpp`'s NIC discovery into `uefi_virtio.hpp` / `uefi_intel.hpp`
selected by one include, so `app_main` has no `#if` on the NIC.

### 4. Compile-time variant macros are an undeclared configuration language (high)

Verified. 18 distinct `VTR_WEB_APP_*` macros, about 240 uses
(`rg -oNI "VTR_WEB_APP_[A-Z0-9_]+" examples platforms cmake CMakePresets.json tools -g '!*.md' | sort | uniq -c`):
`BOARD_RPI_3B` 41, `SIM_HTTPS` 26, `TLS` 24, `NIC_LAN95XX` 23, `TEST_SERVICES` 21,
`TLS_THROWAWAY_CREDENTIALS` 20, `TLS_CREDENTIALS` 19, `SIM_INTEL` 11, `TLS_TEST` 10, and so on. No
file lists them, their legal combinations or who sets them. Hazards:

- Two prefixes for the same idea: the twin selects a board with `VTR_WEB_APP_SIM_E1000E` / `_SIM_IGB`
  / `_SIM_GEM` but with `VTR_WEB_APP_BOARD_RPI_3B` (the image's macro) for the Pi; the image selects a
  NIC with `VTR_WEB_APP_NIC_E1000E` (`sim/host.hpp:31-35`, `sim/host.hpp:169-175`).
- Derived macros defined in source: `VTR_WEB_APP_NIC_INTEL` (`uefi.cpp:40`), `VTR_WEB_APP_SIM_INTEL`
  (`sim/board_nic.hpp:10`), `VTR_WEB_APP_SIM_SMALL` (`sim/host.hpp:86`).
- `VTR_WEB_APP_TLS` changes constants in shared headers: `native_connections` 32 or 48
  (`native.hpp:22-26`), `accept_loops` 3 or 4 (`app.hpp:51-55`). A translation unit compiled without
  the macro silently gets the other table size. The same pattern is used for platform demos (one
  source, N images by `-D`: `VTR_SMP_SHORT/DOORBELL/CONSOLE/OVERFLOW` on
  `platforms/uefi-common/demo/smp_demo.cpp`, `VTR_USB_DEMO_BENCH/HUB`, `VTR_DEMO_*`; 30-odd
  definitions across `platforms/*/CMakeLists.txt`).
- `VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS` is at once a CMake cache variable set by two presets
  (`CMakePresets.json`, `kvm-x86_64` and `qemu-aarch64`), a compile definition and a `-D` to a
  `cmake -P` script.

Recommendation: one `examples/web-app/variants.md` section (or a comment block at the top of the
CMake file) listing each macro, who sets it, what it selects, which combinations are built. Replace
the constants that vary by macro with a template parameter or a `build_config` struct the entry file
passes, so a mismatch is a compile error. Use one prefix for board selection in image and twin.

### 5. `examples/web-app/CMakeLists.txt` is the only index of 150-odd tests and has no index of its own (high)

Verified. 575 lines, 58 literal `add_test(` calls, most inside `foreach` loops and three local
functions (`m1_sim_props`, `m1_sim_fault_rows`, `m1_sim_board`, lines 286-330), under a three-way
`if(aarch64-kernel) / elseif(FREESTANDING) / else()` that spans the whole file. To add a test an
agent must find the right branch, the right loop, and the naming pattern.

- The twelve exhaustible resources are listed twice, identically (`CMakeLists.txt:345-348` and
  `409-412`), and a third time as TEST_CASE names (`sim/scenarios.cpp:484-496`) and a fourth as the
  `resource` enum (`sim/host.hpp:101-115`). Each CMake entry is a substring filter on the TEST_CASE
  name (`"m1-sim exhausted: ${r}"`). Renaming a case breaks the ctest test at run time, not
  configure time (the harness fails a binary that runs no case, which does catch it).
- The fault rows are listed five times with small differences (`m1_fault_rows` at 304, and inline at
  375, 449, 481).
- Footprint `--forbid` lists repeat with drift: `m1_footprint_uefi` (179-193) forbids 22 patterns,
  the Intel ones (135-146) five, the kernel one (50-56) six. Whether the shorter lists are intended
  or forgotten is not said.
- Timeouts are bare numbers (60, 90, 120, 150, 180, 240, 300, 600, 1800) with the reason given for
  about a third.
- 17 review-id references in this one file (`P9R-12`, `M4R-7`, `M4RR-4`, `CA-10`, `L5.16`,
  `P13B-C1`, `CA-4`, `M4R-1`, ...). They say where a test came from, not what it protects; an agent
  cannot resolve `L5.16` without searching `plan/`.

Recommendation: split by build family into `cmake/` includes beside the file (`uefi.cmake`,
`kernel.cmake`, `linux.cmake`, `twins.cmake`), each opening with a table of targets and tests. Put
the resource and fault-row lists in one variable each. Add `m1_footprint(NAME ... TARGET ... FORBID
... REQUIRE ...)` with a shared base list. Generate the per-row ctest names from the binary
(`--list-cases`) at configure or build time instead of mirroring TEST_CASE names by hand.

### 6. CMake helpers: arguments documented by one line each, vocabulary undefined (medium)

Verified.

- `cmake/README.md` is four lines and names no function. `vtr.cmake:1-8` shows one usage example.
  `vtr_library`'s six `KIND` values (`vtr.cmake:146`) are not explained anywhere in `cmake/`; the
  `new-library` skill lists four of them (`.claude/skills/new-library/SKILL.md:40` omits `platform`
  and `tool`). What `KIND` changes: only the manifest entry and, for `tool`, no install
  (`vtr.cmake:177-180`); an agent has to read the body to learn that.
- `HOSTED_ONLY` is parsed and never used (`vtr.cmake:145`; `rg HOSTED_ONLY` finds only that line).
- `registry.json` uses a second vocabulary: `portable`, `driver`, `hosted`, `native`. `native`
  mixes `KIND machine` libraries (`x86_64`, `aarch64`, `cortex_m`, `riscv`), `KIND platform` ones and
  two directories that define no library at all (`rpi-3b`, `rpi-zero-2w`). `KIND tool` components
  (`testing`, `bench`) are in no list. The `_doc` array explains the lists' effect but not this
  mapping, nor what to add where for a new board (a `native` entry and a `freestanding.<profile>.components`
  entry, as `rpi-3b` has both).
- `tools/registry.py:31-33` documents `freestanding(processor)` as "x86_64, aarch64, arm"; the keys
  are profiles and include `aarch64-kernel` and `riscv32`.
- Defaults live in bodies: `vtr_test` TIMEOUT 120 scaled by `VTR_TEST_TIME_SCALE`
  (`vtr.cmake:242-245`), but `vtr_benchmark` and `vtr_example` set unscaled 120 and 60
  (`vtr.cmake:274,302`), and hand-written `add_test`s must multiply themselves (`vtr.cmake:45`;
  web-app does through `m1_sim_props`, the Python tests do not).
- The dependency-loop block is copied seven times (`vtr.cmake:217-222, 263-268, 288-293, 323-328`;
  `vtr-native.cmake:30-35, 62-67, 81-86`).
- `vtr_qemu_test` (`vtr-native.cmake:130`) documents EXPECT and ARGS but ARGS are `qemu_run.py`
  flags, documented only by that script's argparse; `--forbid`, `--expect-status`, `--smp`,
  `--sd-pattern` are discovered by copying a neighbour.
- Hidden protocol with `tools/check.py`: a `build-target:<name>` ctest label tells `check.py` what
  to build (`tools/check.py:289-303`). `vtr_qemu_test` adds it only for kernel images without
  `--dtb` (`vtr-native.cmake:164-166`); hand-written tests add it by hand
  (`CMakeLists.txt:65-66, 105`). Not mentioned in `cmake/`.
- Cross-directory state through cache and global properties with no list: `VTR_UEFI_ARCH`,
  `VTR_MCU_IMAGES`, `VTR_MCU_LINKER_SCRIPT`, `VTR_KERNEL_LINKER_SCRIPT`, `VTR_KERNEL_DEFAULT_ARGS`,
  `VTR_DTB_<name>`, `VTR_PLATFORM`, `VTR_FREESTANDING_PROFILE`, `VTR_URING_RUNS`,
  `VTR_TEST_TIME_SCALE`, global property `VTR_NETSTACK_IPV6_SYMBOLS`. `platforms/rpi-3b` uses
  `VTR_DTB_raspi3b`, which exists only because it called `vtr_require(aarch64-kernel)` first
  (`platforms/rpi-3b/CMakeLists.txt:11,31`).

Suspected, not verified by a run: `examples/web-app/CMakeLists.txt:4-8` builds `m1_forbid_ipv6` from
the global property with no check that it is non-empty; if the property were unset (netstack
renamed it, or the example were configured first) every IPv6 footprint gate would pass vacuously.

Recommendation: write `cmake/README.md` as the reference: one section per function with every
argument, default and side effect, the KIND table, the registry-to-KIND mapping, the list of
variables a platform must set, the label protocol, and "to add a board / an image / a QEMU test, do
this". Delete `HOSTED_ONLY`. Factor the deps loop into `_vtr_dep_targets(out ...)`. Add
`if(NOT m1_ipv6_symbols) message(FATAL_ERROR ...)`.

### 7. Names in the image helpers that no longer mean what they say (medium)

Verified.

- `VTR_UEFI_ARCH` holds `cortex-m`, `riscv32` and `aarch64-kernel`, none of which is UEFI
  (`vtr-native.cmake:7-17`); it is really "qemu_run.py's --arch".
- `qemu_run.py:163` `MCU_ARCHES = ('cortex-m', 'riscv32', 'aarch64-kernel')`: the kernel profile is
  not a microcontroller; the tuple means "no firmware vars file".
- `platforms/uefi-common` is linked by `aarch64-kernel` too (`platforms/aarch64-kernel/CMakeLists.txt:14,61`),
  which is not UEFI; `platforms/README.md:17` says so, `runtime.cpp:1-2` does not.
- `platforms/rp2350-gpsdo-hat` is `KIND platform HEADER_ONLY` with `include/vtr/gpsdo_hat/` and
  namespace `vtr::gpsdo_hat`: an application composition (1,500 lines of headers) under `platforms/`,
  where the other board compositions keep their code under `examples/`. Two layouts for "a board
  composition".
- `m1_` prefixes everything about the web app including M4 TLS tests and phase 13b boards;
  `web_app_` prefixes targets; the twin's namespace is `m1_sim`, the app's `web_app`. An agent
  searching for "web-app tests" by `web_app` finds none.

Recommendation: rename `VTR_UEFI_ARCH` to `VTR_IMAGE_ARCH`, `MCU_ARCHES` to `NO_FIRMWARE_ARCHES`,
`uefi-common` to `native-common`; state the `m1_` = web-app convention in `examples/web-app/README.md`.

### 8. The platform "arch-neutral names" are a concept with no definition in code (medium)

Verified. Decision 0036 says every platform header defines `clock`, `entropy`, `interrupt_lines`,
`mmio`, `config_access`, and compositions also rely on `memory()`, `heap_bytes`, `default_frames()`,
`frame_counters`, `idle_source`, `identity_dma`, `print`, `write`, `print_boot_timing()`,
`pci_config()`, `pci_bridge()`, `finish()`, `app_main()`. Each of five `platform.hpp` files declares
its own copy (`struct frame_counters` is declared four times: `rg -n "struct frame_counters" platforms`).
The list of names lives in a decision record; nothing checks that a new platform provides them
except that some composition fails to compile. The placement also differs: at the end in
`aarch64-kernel/.../platform.hpp:159-165`, in the middle in `x86_64-uefi/.../platform.hpp:55-71`.
The same holds for the twin's `app_host`: `sim/host.hpp:6-29` documents about 25 required members in
a comment, with no concept.

Recommendation: a `platforms/common/platform_contract.hpp` with `frame_counters` and a
`static_assert`-style check (a concept over a tag, or a small translation unit each platform
compiles) naming every required symbol; the same for `app_host` (a `board_host` concept asserted at
the end of each `board_*.hpp`).

### 9. Python test drivers: hand-parsed flags, duplicated QEMU command line (medium)

Verified.

- `m1_test.py:319-353` and `interop_test.py:41,168-173` parse `sys.argv` with
  `'--flag' in sys.argv[3:]`. An unknown or mistyped flag is ignored: `--shiped` runs the non-shipped
  checks against the shipped image. The other drivers split: argparse in `mq_echo_test.py`,
  `mq_http_test.py`, `storage_test.py`, `perf_test.py`, `soak_test.py`, `qemu_run.py`; positional
  `sys.argv` in `examples/https/*.py`, `examples/sntp-tool/*.py`, `startup_refused.py`.
- The x86-64 QEMU command line is written out in `m1_test.py:412-420` and `interop_test.py:155-162`
  (and in CLAUDE.md) although `qemu_run.qemu_command` builds it (`tools/test-runner/qemu_run.py:166-194`).
  `m1_test.py:407-410` first builds the AArch64 command with `arch='aarch64'` hard-coded, then
  `m1_test.py:411` overwrites it for x86-64: for x86-64 the image is copied and the first command
  discarded.
- `m1_test.py` is one 220-line `main()` (318-541) with `kind`, `board`, `nic`, `arch`, `https`,
  `shipped`, `idle` crossed by nested `if`s; `--board` accepts `zero2w|3b` while CMake and macros say
  `zero_2w` / `ZERO_2W` / `rpi-zero-2w`.
- Documentation drift: `examples/web-app/README.md:266` gives the usage as
  `<linux-sockets|linux-tap|uefi>`; the script also takes `kernel`, `--board`, `--machine`, `--dtb`,
  `--https`, `--ca` (its own docstring, `m1_test.py:4-6`, is current). `qemu_run.py:2-4` says it boots
  "a UEFI image ... or a microcontroller ELF"; it also boots arm64 kernel images on four boards.
- Location: `examples/web-app/tests/`, `multiqueue-*/tests/`, `storage-demo/tests/` vs scripts at the
  example's top level in `https/`, `sntp-tool/`, `contour-wav/`. `tools/test-runner/` has no README.
- Strings the drivers wait for are printed by C++ in several files with no shared constant or
  comment at the print site: `link up`/`link down` (`m1_test.py:504-510`), `vtr.dump`,
  `vtr.uptime_ms` (`soak_test.py:129-133`, `tools/soak/summary.py`), `platform_frames.allocated`
  (`m1_test.py:255-260`), the twin's `stats_keys` such as `"\npool.tso.count 8 gauge\n"`
  (`sim/board_nic.hpp:47`), which mirrors the `8` in `fixed_buffer_pool<65536, 8>` at
  `sim/board_nic.hpp:126`.

Recommendation: argparse with subcommands in `m1_test.py` and `interop_test.py` (unknown flags
fail); one `qemu_run.qemu_command` call for every arch with a `nic_device` parameter; a
`tools/test-runner/README.md` with the flags and the exit protocol; a `// m1_test.py waits for this
line` comment (or a shared `console.hpp` of format strings) at each print site.

### 10. Top-level maps are stale (medium)

All verified against the tree; see the table below. The effect: an agent that trusts
`platforms/README.md` does not learn `rp2350-gpsdo-hat` exists, one that trusts `examples/README.md`
does not learn `examples/https` exists, and one that trusts `tests/README.md` looks for
`examples/web-app/sim.cpp`.

Recommendation: generate the tables' first columns from the directory listing and the registry in a
check (`tools/check.py lint` could fail when a directory under `platforms/` or `examples/` is not
named in its parent README); drop phase numbers from the maps.

### 11. Comments cite review and plan ids instead of stating the invariant (low to medium)

Verified: 99 matches of `review <ID>` or `finding <ID>` in the slice's non-Markdown files
(`rg -oNI "\(?review [A-Z0-9]+-[A-Z0-9]+|finding [A-Z0-9]+-[A-Z0-9]+" examples platforms cmake CMakeLists.txt tests -g '!*.md' | wc -l`),
plus dated measurements in code and CMake comments (`examples/web-app/CMakeLists.txt:337-340`,
`platforms/rp2350-gpsdo-hat/CMakeLists.txt:26-28`, `sim/board_nic.hpp:59-60`). Most of these comments
do also state the reason, which is the saving grace; the id is then noise. A few are id-only:
`vtr.cmake:76` "(review C-G4)", `CMakeLists.txt:343` "(L5.16)", `rp2350-gpsdo-hat/CMakeLists.txt:5`
"items F3 and F4". Milestone and phase tags age the same way: "M1b item 4" (`CMakeLists.txt:300`,
`sim/twin.hpp:1`), "(Phase 6, done)" (`examples/README.md:9`).

Recommendation: rule: a comment states the invariant; ids go in the commit message and the plan.
A lint could flag `review [A-Z0-9]+-` in `.cpp/.hpp/.cmake`.

### 12. Other examples repeat device discovery (low)

Verified: `struct found_device` and the virtio-net PCI scan, probe and DMA allocation are repeated in
`examples/web-app/uefi.cpp:275-312,348-359`, `examples/multiqueue-echo/uefi.cpp:182-208`,
`examples/multiqueue-http/uefi.cpp:184-216`; `storage-demo/uefi.cpp:305` has its own for virtio-blk
and NVMe. A `virtio::find_net(cfg)` (or `pci::find_first(cfg, vendor, ids)`) in the driver would
remove four copies. Executor sizes are bare literals elsewhere (`fixed_executor<8>`, `<16>`, `<64>`,
`<256>` across the examples) where web-app derives and asserts its number (`app.hpp:64-67`).

## Wrong or stale comments and docs

| path:line | says | actually |
|---|---|---|
| `examples/web-app/CMakeLists.txt:1` | "one app source (app.hpp), three composition roots" | six entry files (`linux_sockets.cpp`, `linux_tap.cpp`, `uefi.cpp`, `kernel.cpp`, `rpi.cpp`, `sim/`), nine-plus images; the Pi images are not defined in this file |
| `examples/README.md:9-15` | "(Phase 6, done) ... three composition roots" | same; no mention of Intel NICs, GEM, Pi, TLS |
| `examples/README.md` (whole list) | nine examples | `examples/https/` exists and is not listed |
| `examples/web-app/native.hpp:1-2` | "(UEFI, Linux TAP, simulator) ... so the three build the same stack" | also `kernel.cpp` and `rpi_app.hpp` include it |
| `examples/web-app/README.md:67` | "`native.hpp`: what the three native-stack compositions share" | five families |
| `examples/web-app/README.md:266` | `m1_test.py <linux-sockets|linux-tap|uefi>` | also `kernel`; flags `--board --machine --dtb --https --ca` not listed there |
| `examples/web-app/sim/board_nic.hpp:36-37` | "with the same pool sizes as the bootable image" | receive side differs: image `rx_pool` 384 (`uefi.cpp:82`), twin 160 + 256 with a 128 ring (`board_nic.hpp:119-122`); the later comment at 120-121 explains it |
| `tests/README.md:5` | twins live in `examples/<name>/sim.cpp` | web-app's is the directory `examples/web-app/sim/` (nine files) |
| `tests/README.md:37` | large file `examples/web-app/sim.cpp` "not split" | it was split into `sim/` |
| `tests/README.md:9` | "`freestanding/`: kvm-x86_64 only" | built under any `VTR_FREESTANDING` profile (`CMakeLists.txt:43-67`) |
| `platforms/README.md:10-24` | table of platforms | `rp2350-gpsdo-hat` missing; "Everything up to phase 12 runs on QEMU"; future rows cite phases 13 and 14 where CLAUDE.md puts cloud hosts in 14 and hardware in 15; a future row `rpi-zero2w`, `rpi3b` beside existing `rpi-zero-2w`, `rpi-3b` |
| `platforms/uefi-common/src/runtime.cpp:1-2` | "shared by the UEFI platforms (x86_64-uefi, aarch64-uefi)" | also compiled into `aarch64-kernel` (`platforms/aarch64-kernel/CMakeLists.txt:14`) |
| `cmake/README.md:3-4` | "sanitizer and warning profiles, and package-config export" | sanitizers are in `CMakePresets.json`, not `cmake/` |
| `benchmarks/README.md:3-5` | holds "pay-for-use checks that act as release gates: binary footprint per profile, hot-type sizes, allocation counts" | holds only `compare/`; footprint gates are ctest tests in the examples' and platforms' CMake |
| `tools/registry.py:31-33` | `freestanding(processor)`: "x86_64, aarch64, arm" | keys are profiles: also `aarch64-kernel`, `riscv32` |
| `tools/test-runner/qemu_run.py:2-4` | boots UEFI images or microcontroller ELFs | also arm64 kernel images (`qemu_command_kernel`, line 132) |
| `cmake/vtr.cmake:145` | accepts `HOSTED_ONLY` | parsed, never read |
| `.claude/skills/new-library/SKILL.md:40` | `KIND portable|driver|hosted|machine` | also `platform`, `tool` (`vtr.cmake:146`) |

## Public-API comment coverage

- `platforms/x86_64-uefi/.../platform.hpp` and `platforms/aarch64-kernel/.../platform.hpp` (read in
  full): about 90% of declared functions and types have a comment; about 80% of those are enough to
  call the function without the body (they give the calling core, ordering such as "before
  start_cores", what false means, units). The `using x86_64::...` re-exports (30 names) carry only
  group labels; the contract is in `hal/x86_64`. Missing: `print_boot_timing`, `info()` fields on
  aarch64-kernel, `reset()` preconditions.
- `examples/web-app/app.hpp` (first 150 lines): the Env requirements block (`app.hpp:8-27`) covers
  every capability with its type; constants each have a reason. About 95% / 85%. Missing from the
  Env list: `on_link(addr)`, `on_mdns_state`, `address_events` (the last two are documented further
  down at `app.hpp:102-117`, `on_link` not at all in what I read), so the list at the top is not the
  whole contract.
- `examples/web-app/sim/host.hpp`: the `app_host` contract comment covers all members (100%), about
  70% usable alone (several are a phrase: "work_per_frame (passes a frame may cost)").
- `cmake/vtr.cmake` / `vtr-native.cmake`: every public function has a comment (100%); about 40% let
  a caller use it without reading the body (arguments and defaults are mostly not listed:
  `vtr_library`, `vtr_test LABELS/ARGS/SHARDS` partly, `vtr_benchmark`, `vtr_fuzz CORPUS`).
- `tests/m1_test.py`: module docstring complete for flags; helper functions mostly without docstrings.

## Inconsistencies between components

| job | variants | suggested standard |
|---|---|---|
| Where a board build of the app is defined | `examples/web-app/CMakeLists.txt` (UEFI, GEM); `platforms/rpi-*/CMakeLists.txt` (Pi) | one rule, see finding 2 |
| Where a board composition's code lives | `examples/web-app/rpi_app.hpp`; `platforms/rp2350-gpsdo-hat/include/vtr/gpsdo_hat/` | code beside the app, `platforms/<board>` for the image definition and board docs |
| Sharing image code with its twin | one class used by both (`rpi_app.hpp`, `gem_link.hpp`); re-declared in the twin (`sim/board_nic.hpp`, `sim/env.hpp`) | the `rpi_app.hpp` way |
| Board selection macro | `VTR_WEB_APP_NIC_*` (image), `VTR_WEB_APP_SIM_*` (twin), `VTR_WEB_APP_BOARD_RPI_*` (both) | one prefix for both |
| Twin layout | `sim.cpp` (seven examples), `sim/` directory (web-app), `tests/twin.hpp` + `twin_test.cpp` (gpsdo-hat), `platforms/rpi-3b/sim_sd.cpp` | `sim/` when over about 500 lines, else `sim.cpp`; say so in `tests/README.md` |
| App header name | `app.hpp`, `client_app.hpp`, `https_app.hpp`, `multicore_app.hpp`, `mq_http.hpp`, `proxy_app.hpp`, `sntp_app.hpp` | `app.hpp` |
| Entry file name | `uefi.cpp`, `kernel.cpp`, `rpi.cpp`, `linux_sockets.cpp`, `main.cpp`, `https.cpp`, `proxy.cpp`, `client.cpp`, `sntp_tool.cpp` | `<profile>.cpp` (`linux.cpp`, `uefi.cpp`, `kernel.cpp`) |
| Python driver location and CLI | `tests/` subdirectory vs example root; argparse vs hand-parsed `sys.argv` | `tests/`, argparse |
| Footprint gate name | `m1_footprint_<build>`; `rpi_3b_footprint`; `gpsdo_hat_fw_footprint`; `<component>_footprint` from `vtr_example` | `<target>_footprint` |
| Test timeout scaling | `vtr_test` scales; `m1_sim_props` scales by hand; `vtr_benchmark`, `vtr_example`, Python `add_test`s do not | one `vtr_set_timeout(test seconds)` used everywhere |
| Board identifier spelling | `rpi-zero-2w` (dir), `zero_2w` (target), `ZERO_2W` (macro), `zero2w` (`m1_test.py --board`), `rpi-zero2w` (`platforms/README.md:23`) | dir name; underscores only where CMake targets need them |
| Arch-neutral names placement in `platform.hpp` | middle (x86_64-uefi), end (aarch64-uefi, aarch64-kernel) | a shared contract header, finding 8 |
| Platform README sections | consistent across x86_64-uefi, aarch64-kernel, rpi-3b ("Ownership, interrupts, allocation", "Not supported", "Known hazards", "Verification", "Benchmarks") | keep; examples' READMEs have no common sections (web-app: HTTPS, Performance, Soak, Tests) |

## Duplicated helpers

| what | copies |
|---|---|
| The seven app/stack pools (`conn_pool` ... `rx_pool`) | `uefi.cpp:75-82`, `kernel.cpp:50-57`, `linux_tap.cpp:27-33`, `rpi_app.hpp:224-234`, `sim/board_nic.hpp:114-126`, `sim/board_gem.hpp:76-83` (and three of them in `linux_sockets.cpp:20-22`) |
| `struct env` accessors (`timers`, `spawner`, `http_listener`, `mdns_socket`, `address`, `on_link`, pools, `hostname`, `rng`, `configure_network`) | `uefi.cpp:105-157`, `kernel.cpp:65-99`, `linux_tap.cpp:72-118`, `rpi_app.hpp:58-104`, `sim/env.hpp` + `sim/env.cpp` |
| Pool lines of `report_counters` (`pool.conn` ... `pool.reasm`) | `uefi.cpp:190-196`, `kernel.cpp:112-118`, `linux_tap.cpp:130-136`, `rpi_app.hpp:95-101`, `sim/board_nic.hpp:179-185` |
| `platform_frames` counter group | `uefi.cpp:197-202`, `kernel.cpp:119-124`, `rpi.cpp:64-69` |
| `to_serial`, `ms(time::instant)` | `uefi.cpp:206-208`, `kernel.cpp:127-129`, `rpi.cpp:81-82`, `rpi_app.hpp:254` |
| `address_changed` hook | `uefi.cpp:212-218`, `kernel.cpp:131-137`, `linux_tap.cpp:141-147`, `rpi_app.hpp:255-261` |
| `on_mdns_state` "ready:" line | `uefi.cpp:220-230`, `kernel.cpp:139-144`, `rpi_app.hpp:66-71` |
| `struct dump` + `dump_counters` | `uefi.cpp:236-247`, `kernel.cpp:147-158`, `rpi.cpp:85-96` |
| `root_rng` + `new_key()` | `uefi.cpp:92-93`, `kernel.cpp:62-63`, `rpi.cpp:77`, `linux_common.hpp` |
| Stack bring-up block | `uefi.cpp:379-404`, `kernel.cpp:245-267`, `linux_tap.cpp:181-205`, `rpi_app.hpp:175-205`, the twins' `.cpp` |
| TLS key bytes to `tls_signer` | `uefi.cpp:409-413`, `sim/env.cpp` `test_key()` |
| Intel/virtio NIC counter tables | `uefi.cpp:165-186`, `sim/board_nic.hpp:164-175` (the twin's lists are shorter than the image's) |
| `found_device` + virtio-net PCI scan | `examples/web-app/uefi.cpp:275-312`, `examples/multiqueue-echo/uefi.cpp:182-200`, `examples/multiqueue-http/uefi.cpp:184-208` |
| x86-64 QEMU command line | `tools/test-runner/qemu_run.py:194`, `examples/web-app/tests/m1_test.py:412-420`, `examples/web-app/tests/interop_test.py:155-162` |
| `struct frame_counters` | four `platform.hpp` files (x86_64-uefi:90, aarch64-uefi:51, aarch64-kernel:61, mps2-an505:38) |
| CMake deps-to-targets loop | seven copies, finding 6 |
| Exhaustible-resource list | `examples/web-app/CMakeLists.txt:345-348`, `409-412`; `sim/scenarios.cpp:484-496`; `sim/host.hpp:101-115` |

## Good exemplars

- `examples/web-app/rpi_app.hpp:1-14`: the header says what the file owns, what stays in `rpi.cpp`
  and why the split exists (image and twin run one copy). The model for every composition.
- `examples/web-app/app.hpp:8-27`: the Env capability list, with "optional:" entries and what each
  one switches on; and `app.hpp:56-67`, a derived constant (`timers_needed`) with its accounting and
  a `static_assert` against the chosen size.
- `platforms/aarch64-kernel/include/vtr/platform/platform.hpp:103-113` (`bind_irq`/`rearm_irq`) and
  `x86_64-uefi/.../platform.hpp:113-125` (`start_cores`, `interrupt_core`): contracts that state the
  calling core, call order, level vs edge behaviour and every false return.
- `examples/web-app/sim/twin.hpp:1-41` and `sim/host.hpp:1-35`: a scenario index, a file index and
  the full board-host contract before any code.
- `examples/web-app/native.hpp:35-48`: each constant with the reason and the arithmetic behind it
  (why 128 KiB, why 2 s).
- `cmake/registry.json` read by both CMake and Python (`vtr.cmake:76-98`, `tools/registry.py`): one
  list instead of two; and `vtr_test`'s `SKIP_RETURN_CODE 77` and SHARDS comments (`vtr.cmake:229-249`).
- TEST_CASE names in `sim/*.cpp` state the behaviour ("a failing bulk accept backs off instead of
  spinning", `sim/long_runs.cpp:173`).
- Platform READMEs share section names (see the inconsistency table's last row).

## Suggested rules or checks

1. **Composition README opens with a build table** (target, entry file, defined in, preset, macros,
   driver, entropy, twin, acceptance test). Lint: every executable target in a composition's CMake
   appears in its README table.
2. **Image and twin share one composition class**; a twin may not re-declare pools or the env. State
   it in `plan/rules.md` beside "every composition has a simulated twin".
3. **Variant macros are declared**: each `VTR_<APP>_*` macro is listed in one place with who sets it;
   no macro may change a constant in a shared header (pass it as a parameter). Lint: a
   `VTR_WEB_APP_*` token not in the list fails.
4. **`cmake/README.md` is the reference** for every `vtr_*` function, `KIND`, the registry keys, the
   variables a platform sets, the ctest labels (`m1`, `sim`, `qemu`, `netns`, `footprint`, `long`,
   `interop`, `build-target:`) and the steps to add a board, an image, a QEMU test, a twin row.
5. **Directory maps are checked**: every directory in `platforms/`, `examples/`, `tests/` is named in
   its parent README (a 20-line script in `tools/check.py lint`).
6. **No review or plan ids in code or CMake comments**; state the invariant. Lint on
   `review [A-Z0-9]+-[A-Z0-9]+` and `finding [A-Z0-9]+-`.
7. **Python test drivers use argparse** and build QEMU commands only through `qemu_run`; unknown
   flags fail.
8. **Strings a test waits for are marked** at the print site, or come from one header.
9. **Lists mirrored between CMake and C++ are generated**, or have a test that compares them (the
   resource list against `--list-cases`).
10. **A platform contract header** with the arch-neutral names and `frame_counters`, asserted by each
    platform; a `board_host` concept asserted by each twin board.
