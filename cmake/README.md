# cmake

The build helpers every component, image and test uses, and the registry of components.
The build profiles (compilers, sanitizers, optimization) are the presets in
`CMakePresets.json` at the root; the toolchain files for the cross and freestanding
builds are in `toolchains/`.

- `vtr.cmake`: the compile profile, the component helpers, packaging and the manifest.
- `vtr-native.cmake`: bootable images and their QEMU tests (freestanding builds only).
- `vtr-wasm.cmake`: WebAssembly modules and their tests in a browser (the preset `wasm`).
- `registry.json`: the one list of components, areas and profiles that CMake and the
  tools read (through `tools/registry.py`).

## The presets (`CMakePresets.json`)

There is one preset per profile, and each builds in `build/<preset>/`. `tools/check.py`
takes one with `-p`; without it, it takes `linux-gcc`.

| Presets | What they build |
|---|---|
| `linux-gcc`, `linux-clang`, `linux-asan`, `linux-tsan`, `linux-fuzz`, `linux-coverage`, `linux-fma`, `linux-aarch64` | Linux programs, the unit tests and the simulated twins |
| `windows-clang` | Windows programs, from WSL2, for the components that support it |
| `linux-clang-shipped` | the same as `linux-clang` without the async frames of the development presets, so what somebody gets who builds vtr alone: the benchmark suite's server and load tool (`benchmarks/suite/`), and nothing else. No tier runs it |
| `linux-clang-native`, `windows-clang-native` | `linux-clang-shipped` and `windows-clang` with `-march=native`: vtr's server for the rows of TechEmpower's tests (`benchmarks/suite/techempower.md`), and nothing else. No tier runs them |
| `kvm-x86_64`, `kvm-x86_64-1core`, `qemu-aarch64` | UEFI images, which run under QEMU |
| `qemu-aarch64-kernel` | AArch64 kernel images for the board models |
| `qemu-cortex-m`, `qemu-riscv32` | the constrained profile, which has no heap |
| `wasm` | WebAssembly modules, tested in a headless browser |

The compilers: GCC 14 and Clang 20 on Linux; Clang 20 for the images and WebAssembly, and
for Windows with the headers and libraries of Visual Studio's Build Tools, and LLVM 20's
development headers (decision 0210); `arm-none-eabi` and `riscv-none-elf` GCC for the
microcontrollers. CMake 3.28.3, Ubuntu 24.04's, cannot generate this tree, though it
builds a project that uses vtr; CMake 4.5 does both.

### Link-time optimization

No preset has it. For a Linux program of your own, set
`CMAKE_INTERPROCEDURAL_OPTIMIZATION=ON`. With Clang 20 that is ThinLTO, and hello_web as a
Linux process is 16.7% smaller. Parsing a browser's request head takes 9 to 18% less time,
a request through the HTTP server 2 to 7%, and scanning a large head about the same. With
GCC 14 also set `CMAKE_LINKER_TYPE=BFD`: the link fails with `lld`, which the presets
choose.

Do not use it for images: `boot_smoke` does not link, and hello_web's grows by 11.3%.
`plan/phase-12k-review-speed-findings.md`, item 11, has the measurements.

## The compile profile (`vtr.cmake`)

| Target | What it adds |
|---|---|
| `vtr_warnings` | `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` and more; `-Werror` with `VTR_WERROR=ON` (the `base` preset sets it, so every preset has it) |
| `vtr_profile` | `-ffunction-sections -fdata-sections` with `--gc-sections`, `-ffp-contract=off`; on a no-OS build `__GXX_MERGED_TYPEINFO_NAMES=1`. Exceptions and RTTI stay on (decision 0096); the image helpers in `vtr-native.cmake` link `unwind` and `cxxabi` into every image |

Every executable and compiled library the helpers below make links both privately. A
header-only library cannot: its headers are compiled with its consumer's flags.

`VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 items 4 and 5) makes `vtr_profile`
define the macro of that name for every target, so no two files of a build see a coroutine
frame differently. Its default is on for the 64-bit no-OS images (x86-64, AArch64) and off
for every hosted build, so a library configured alone does not pay for it on each await;
the Linux development presets (linux-gcc, linux-clang, linux-asan, linux-tsan, linux-fuzz,
linux-coverage, linux-fma, linux-aarch64) turn it on through the hidden `async-frames`
preset in `CMakePresets.json`, and the simulated twins build under them. It stays off on
windows-clang, wasm and the 32-bit microcontroller presets (qemu-cortex-m, qemu-riscv32).
Claude's reading: a microcontroller build that wants the chain configures with
`-DVTR_ASYNC_FRAMES=ON`. That turns the option on for the whole build, not for one image,
since every library's coroutines are compiled with it.

The final consumer may set `VTR_NO_GC_SECTIONS` to select `--no-gc-sections` in the
profile. The all-library freestanding link probe uses this to check unresolved symbols
even in unused sections; ordinary consumers retain the default GC policy.

`vtr.cmake` also turns off C++ module scanning (`CMAKE_CXX_SCAN_FOR_MODULES`, decision
0005: no modules), which would add a scan step to every object and, on gcc, a
`-fmodules-ts` flag that ccache refuses.

## vtr in another project (`vtr.cmake`)

[Using the libraries](../libraries/USAGE.md#in-your-own-program) shows how a project
outside this repository includes `vtr.cmake`; `tests/consumer/` builds such projects.

- `VTR_IS_GUEST` is then true: the top directory of the build is not in this repository.
- `VTR_BUILD_TESTS`, `VTR_BUILD_EXAMPLES`, `VTR_BUILD_BENCHMARKS` and `VTR_INSTALL` are
  options, off by default for a guest and on otherwise. Without `VTR_INSTALL`, installing
  the project installs nothing of vtr's.
- The C++ standard, the extensions and the other `CMAKE_CXX_*` settings are set in vtr's
  own directories only.

In a hosted build `vtr::allocators` links `vtr::system-pages`, an archive with the
operating system's page source (decision 0113 item 5), so every program that takes memory
from vtr has it. A program with a page source of its own in a library sets the property
`VTR_OWN_SYSTEM_PAGES` on its target, which leaves the archive out.

## Component helpers (`vtr.cmake`)

A component's `CMakeLists.txt` is a project of its own (see `libraries/net/http` for a
complete one):

```cmake
cmake_minimum_required(VERSION 3.28)
project(vtr-<name> VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)
vtr_library(NAME <name> KIND portable [HEADER_ONLY] [DEPS ...] [SOURCES ...])
vtr_test(NAME <name>_test SOURCES tests/<name>_test.cpp DEPS <name>)
```

Dependencies are always component names (`async-io`), never target names; a helper adds a
missing dependency from its directory (`vtr_require`), so order does not matter.
`random-system` in `DEPS` stands for `random-linux` or `random-windows`, whichever is for
the system that is built for; `vtr::random-system` is its target (decision 0242).
`x509-system` stands for `x509-linux` or `x509-windows` in the same way, `net-system` for
`net-linux` or `net-windows`, and `log-system` for `log-linux` or `log-windows`. A test,
example or benchmark whose `DEPS` stand on `iocp`, however far below, is linked with a
guard, which ends it when it would listen on an address that other computers reach. One on
`x509-windows` has a guard that ends it when it asks one of Windows' own engines for a
certificate chain. `ASKS_NAMES`, an option of `vtr_test`, `vtr_benchmark` and
`vtr_example`, lets it have the UDP sockets with which name servers are asked.

| Function | Arguments | What it does |
|---|---|---|
| `vtr_library` | `NAME`, `KIND`, `HEADER_ONLY`, `DEPS`, `SOURCES` | Target `vtr_<name>` (`-` as `_`) with alias `vtr::<name>`: an `INTERFACE` library when `HEADER_ONLY`, else `STATIC`. Records the component in the manifest, and installs it with a package config (`find_package(vtr-<name>)`; only the same minor version is compatible while 0.x) unless `KIND tool` |
| `vtr_test` | `NAME`, `SOURCES`, `DEPS`, `LABELS`, `ARGS`, `TIMEOUT` (120 s), `SHARDS`, `REFUSES_NTH` | A test binary on the in-tree harness (`testing`), registered with ctest; skipped in freestanding builds. `REFUSES_NTH` builds the test, with the sources of the static libraries it links, so that `vtr/allocators/testing/refuse_nth.hpp` can refuse a block of the default pool. `TIMEOUT` is multiplied by `VTR_TEST_TIME_SCALE`. `SHARDS N` registers `NAME_1` to `NAME_N`, each running every N-th case. Exit 77 (every case skipped) is a skip. Not registered when it depends on `uring`, or on Linux on `net-system`, and `VTR_URING_RUNS` is false |
| `vtr_benchmark` | `NAME`, `SOURCES`, `DEPS`, `COUNTS <file>` | A benchmark on the in-tree harness (`bench`); ctest runs it once with `--quick` as `NAME_smoke` (label `bench-smoke`, 120 s, unscaled). `COUNTS f`: on linux-clang on an x86-64 also the test `NAME_counts`, which holds the instructions of the cases in `f` within 5 % (`tools/perf/counts.py`) |
| `vtr_size_programs` | `NAME`, `SOURCE`, `PARTS`, `DEPS` | The programs of a README's table of sizes: `SOURCE` built for each of `PARTS` as `NAME_<part>`, with `PART` defined. On linux-clang on an x86-64 the test `NAME_table` compares them with the table, 2 % or 256 bytes either way (`tools/footprint/size_table.py`); no other build of the tree makes them |
| `vtr_example` | `NAME`, `SOURCES`, `DEPS`, `ARGS`, `RUN`, `OUTPUT <file>`, `DRIVER <script.py>`, `STATUS <n>`, `BOARD <processor>`, `FOOTPRINT <component>` | A hosted executable. `RUN`: also the test `NAME_runs` (label `example`, 60 s), which needs exit status 0. `OUTPUT f`: the test also compares what the program prints with `f` (`tools/usage/run_example.py`: `...` matches any text); an example of a usage guide has it. `DRIVER s`: with `OUTPUT`, the script starts the program, whose command is the script's arguments, and what the script prints is compared. `STATUS n`: the exit status that `OUTPUT`'s test expects (0). `BOARD p`, with `SOURCES` and `DEPS` only: a board's code, compiled as an object library on hosts and in the no-OS presets whose `CMAKE_SYSTEM_PROCESSOR` is `p`, never linked or run; the test `NAME_compiles` makes a preset build it. `FOOTPRINT c`: the test `c_footprint` (label `footprint`), which fails if the example links anything outside `c`'s dependency closure and `DEPS` |
| `vtr_throw_trace` | a target | All that `vtr::throw_trace::print` needs to name the calls that led to a throw (decision 0257): links `vtr::throw-trace-capture`, and gives the program its names, files and lines. On Linux that is `vtr_trace_names(... LINES)`, in a UEFI image `elf2efi.py --lines`, on Windows the program's `.pdb` file |
| `vtr_trace_names` | `TARGET`, `APP_SOURCES`, `LINES` | A hosted executable's function-name table (decision 0107 item 10a): after each link, `trace_names.py --append` writes it at the end of the file, classed by `APP_SOURCES`; read back by throw-trace-linux's `appended_names` (web-host's `hosted_symbols`). `LINES` adds the table of source lines. `vtr_app`'s TRACES runs it on the Linux process; `strip` drops it. Refused when configured: a missing LLVM tool, and a link with `-s` |
| `vtr_fuzz` | `NAME`, `SOURCES`, `DEPS`, `CORPUS` | A libFuzzer target with `VTR_FUZZ=ON` (the `linux-fuzz` preset); otherwise a test `NAME_replay` that replays the corpus directory within 60 s (times `VTR_TEST_TIME_SCALE`), and nothing without `VTR_BUILD_TESTS` |
| `vtr_require` | a component name | Adds the component's directory if its target does not exist yet |
| `vtr_system_pages` | `SOURCES`, `LIBS` | A backend's page source, as `vtr::system-pages`: called only by the components that `registry.json`'s `system_pages` names |
| `vtr_target_name` | a name, an output variable | `vtr_<name>` with `-` as `_` |
| `vtr_registry_list` | an output variable, a key path | A JSON array of `registry.json` as a CMake list |

The `KIND` of `vtr_library` says what the component is. It changes the manifest that
`tools/check-deps` reads, and a `tool` is not installed; nothing else.

| KIND | Meaning | Where |
|---|---|---|
| `portable` | names no OS or hardware API | `libraries/<area>/` |
| `hosted` | uses an operating system API | `hal/linux/` |
| `driver` | drives a device through explicit bus, DMA and interrupt interfaces | `hal/` |
| `machine` | CPU and firmware code | `hal/` |
| `platform` | a composition root for a bootable target | `platforms/` |
| `tool` | build and test support (`testing`, `bench`) | `tools/` |

## Images and QEMU tests (`vtr-native.cmake`)

Included by a platform or an image's `CMakeLists.txt` in a freestanding build.

| Function | Arguments | What it does |
|---|---|---|
| `vtr_uefi_image` | `NAME`, `SOURCES`, `DEPS` | `NAME.elf`, `NAME.efi` and `NAME.img` (a FAT ESP with `BOOTX64.EFI` or `BOOTAA64.EFI`), linked with `tools/image-builder/uefi.ld`. A crash's trace names the function that failed and its callers; `SHORT_CRASH_TRACE` leaves that out. Its panics and traces name their frames from the image's function-name table (decision 0107 item 10); `NO_TRACE_NAMES` leaves the table out. `FILES` go into the ESP's root directory |
| `vtr_app` (`cmake/vtr-app.cmake`) | `NAME`, `SOURCES`, `DEPS` | A web application on the preset's web host (`platforms/web-host/README.md`): on a hosted preset the Linux process `NAME` and the twin's library `NAME_sim`; on x86_64-uefi or aarch64-uefi the UEFI image `NAME`; elsewhere nothing |
| `vtr_kernel_image` | `NAME`, `SOURCES`, `DEPS` | `NAME.elf` (a static PIE at 0, with `VTR_KERNEL_LINKER_SCRIPT`) and `NAME.img`, the raw arm64 Image (decision 0050), with the function-name table after its bss (`tools/image-builder/kernel_names.py`) unless `NO_TRACE_NAMES` |
| `vtr_mcu_image` | `NAME`, `SOURCES`, `DEPS`, `LINKER_SCRIPT` | `NAME.elf` and `NAME.map` for a microcontroller, linked with `LINKER_SCRIPT` or else `VTR_MCU_LINKER_SCRIPT` |
| `vtr_image` | as above | The platform's kind of image: MCU, kernel or UEFI |
| `vtr_dtb` | `NAME`, `SOURCE`, `SET` | `NAME.dtb` from a `.dts` by `tools/image-builder/dts2dtb.py` (the machine has no `dtc`), target `NAME_dtb`, its path in `VTR_DTB_<NAME>`; `SET /path:prop=value` makes a variant |
| `vtr_qemu_test` | `NAME`, `IMAGE`, `EXPECT`, `ARGS`, `TIMEOUT` (120 s) | A ctest test that boots `IMAGE` with [qemu_run.py](../tools/test-runner/README.md): each `EXPECT` regex must appear, `ARGS` are its flags. AArch64 timeouts are tripled (TCG). A kernel image without `--machine` in `ARGS` gets `VTR_KERNEL_DEFAULT_ARGS`. Label `qemu` |

### WebAssembly (`vtr-wasm.cmake`)

`hal/wasm` includes it on the preset `wasm` (decision 0238), which builds and tests the
components of the registry's `components.wasm` and nothing else.

| Function | Arguments | What it does |
|---|---|---|
| `vtr_wasm_module` | `NAME`, `SOURCES`, `DEPS` | The module `NAME.wasm`, whose exports are the functions marked `VTR_WASM_EXPORT` |
| `vtr_browser_test` | `NAME`, `PAGE`, `MODULES`, `FILES`, `EXPECT`, `SCREEN` (`srgb` or `p3`), `RUNNER` (a second test, `<name>_runner`, with the letters of GitHub's runner) | A ctest test that opens `PAGE` in a headless browser with [run_page.py](../tools/browser/run_page.py), beside its directory's files, each of `MODULES` as `/<target>.wasm`, each of `FILES` by its name and `/module.js`; it compares what the page reports with the file `EXPECT`. Skipped without a browser |
| `vtr_browser_benchmark` | `NAME`, `SOURCES`, `DEPS` | The sources of a `vtr_benchmark` as the module `NAME_browser.wasm`, at `-O3`, and the test `NAME_browser_smoke`. [browser_bench.py](../tools/perf/browser_bench.py) runs both and prints them side by side |

## Variables set across directories

| Variable | Set by | Meaning |
|---|---|---|
| `VTR_FREESTANDING` | the freestanding toolchain files | a native build: no hosted tests, examples or benchmarks |
| `VTR_FREESTANDING_PROFILE` | `aarch64-kernel.cmake`, else the root from the processor | the key into `registry.json`'s `freestanding` |
| `VTR_PLATFORM` | the root `CMakeLists.txt`, from the registry | the platform component of the profile (`x86_64-uefi`, ...) |
| `VTR_UEFI_ARCH` | `vtr-native.cmake` | `qemu_run.py`'s `--arch`, for every profile, not only UEFI |
| `VTR_MCU_IMAGES` | `vtr-native.cmake` | ON for Cortex-M and RV32: bare ELF images, no firmware |
| `VTR_KERNEL_LINKER_SCRIPT`, `VTR_KERNEL_DEFAULT_ARGS` | `platforms/aarch64-kernel` | the kernel images' linker script; the board a test boots by default |
| `VTR_MCU_LINKER_SCRIPT` | `platforms/mps2-an505`, `platforms/riscv32-virt` | the default MCU linker script |
| `VTR_DTB_<name>` | `vtr_dtb` | a compiled tree's path; `platforms/aarch64-kernel` makes `raspi3b`, `raspi4b`, `zcu102`, so a board directory calls `vtr_require(aarch64-kernel)` first |
| `VTR_MAX_CORES` | `x86_64-freestanding.cmake` (16; the `kvm-x86_64-1core` preset sets 1) | the core count an image supports |
| `VTR_TEST_TIME_SCALE` | `vtr.cmake` | 20 under an emulator, 3 under ASan, else 1; a hand-written `add_test` multiplies its own `TIMEOUT` |
| `VTR_URING_RUNS` | `vtr.cmake` | false under qemu-user and on Windows (no io_uring); tests that need a ring are not registered |
| `VTR_COMPILE_TESTS` | `vtr.cmake` | whether the tests in which the compiler only reads a source (`-fsyntax-only`, a refusal) are registered: once with GCC and once with Clang, so not in a cross build or a Clang build with flags of its own (a sanitizer, FMA), which would repeat linux-clang (checked: `tools/tests/test_compile_tests.py`) |
| `VTR_WINDOWS_VC_ROOT`, `VTR_WINDOWS_SDK_ROOT`, `VTR_WINDOWS_SDK_VERSION` | `windows-x86_64.cmake`, unless the user or the environment does | where Microsoft's compiler tools and the Windows SDK are on this machine (decision 0210) |
| `VTR_WINDOWS_PLUGIN` | `windows-x86_64.cmake` | the compiler plugin it builds from `toolchains/catch_on_stack.cpp` and every compile loads (decision 0210 item 9; needs LLVM 20's development headers) |
| `Python3_EXECUTABLE`, `Python3::Interpreter` | `vtr.cmake`, its one `find_package(Python3)` | the interpreter for generators and script tests. In `add_test` write `${Python3_EXECUTABLE}`: a cross build starts the target `Python3::Interpreter` under its emulator. No other file finds it again (`check.py lint`: `find-python`) |
| `VTR_NETSTACK_IPV6_SYMBOLS` (global property) | `netstack` | the symbols the web app's footprint gates forbid in IPv4-only builds |

## The registry (`registry.json`)

| Key | Holds |
|---|---|
| `areas` | the library areas under `libraries/` |
| `hal_backends` | the `hal/` directories that hold several components (`linux`, `windows`) |
| `components.portable`, `.driver` | built in every profile, and linked whole into the freestanding link probe |
| `components.hosted` | built only in hosted profiles |
| `components.windows` | the components a Windows build has (decision 0210), of any kind; a component joins when its tests pass there |
| `windows_unported_tests` | the test programs of those components that do not compile for Windows, each with its reason: a Windows build has no such test |
| `components.native` | machine and platform components (`KIND machine` and `platform`, and the board directories): in a hosted build only their host tests; in a freestanding one, those of the profile |
| `system_pages` | the portable `library` that links the operating system's page source in a hosted build, and the component that makes it on `linux` and on `windows` (checked by `check_deps.py`) |
| `freestanding.<profile>` | the profile's `platform` and the `components` it builds |
| `footprint` | the exceptions of the footprint gates: `shared` implementations counted as their contract's component, `untracked` components |
| `header_sets.<name>` | headers with no target of their own (`platforms/web-host`): their `dir` and the component `tested_by` (read by the tools only: `check.py gate NAME` runs that component's tests, `check_release.py` the README's scans) |

`KIND tool` components (`testing`, `bench`) are in no list: the helpers add them.

## ctest labels

| Label | Meaning | Who uses it |
|---|---|---|
| `build-target:<target>` | the test needs only this target built (one label per target) | `tools/check.py test` builds those targets instead of the tree, in a fresh tree too (ctest gives no command before the executable exists). `vtr_test`, `vtr_benchmark`, `vtr_example` (its run test and footprint gate) and `vtr_fuzz` add it; `vtr_qemu_test` adds its image and the device tree it boots with; a script test adds by hand one for each file of the build tree it reads |
| `build-nothing` | the test needs nothing built (a compile-only refusal test, a script reading only sources) | `tools/check.py test` runs it with no build |
| `long` | longer than a tier allows (the simulated week) | the tiers exclude it; linux-clang runs it |
| `quiet` | measures real time against a reference | run only on a quiet machine, never in a tier |
| `qemu`, `netns`, `sim`, `m1`, `footprint`, `interop`, `example`, `bench-smoke`, `storage`, `tools` | what kind of test it is | `ctest -L` selection |
| `uring` | drives an io_uring program | excluded on `linux-aarch64` (qemu-user) |

A selection matches whole labels, `ctest -LE '^(long|quiet)$'`: an unanchored `-LE long`
also matches `build-target:<target>` when the target's name holds the word
(`build-target:core_example` under `-LE example`). `tools/tests/test_ci_labels.py`
checks the tiers' selections.

`ci.sh deps` runs `tools/tests/build_target_labels.py --configured --check`, on linux-gcc
and every no-OS preset configured there: a test with neither label, whose command is no
binary of the build tree, fails it unless `tools/check-deps/unlabelled-tests.json` holds
it (the tests of 2026-12-15; the list only shrinks, and `tools/lint/backlog.py
unlabelled-tests` counts it). So does a test whose command names a file of the build tree
that none of its labelled targets makes (an image without its device tree): it would pass
where the file was built before, and fail in a fresh tree. A file that a script finds by
itself, without it being in the command, is not seen.

## To add

- **A library or driver:** the `new-library` skill; its row in `registry.json`
  (`components.portable` or `.driver`, or `.hosted`).
- **A board composition** (as `platforms/rpi-3b`; the whole procedure is the `add-board`
  skill): a directory with a `CMakeLists.txt`
  that, inside `if(VTR_FREESTANDING AND VTR_FREESTANDING_PROFILE STREQUAL "<profile>")`,
  includes `vtr-native.cmake`, calls `vtr_require(<platform>)`, builds its images and
  adds their `vtr_qemu_test`s and footprint gate; the directory in `components.native`
  and in `freestanding.<profile>.components`.
- **An image of an existing platform:** `vtr_image` (or the specific function) with the
  platform component in `DEPS`, then a `vtr_qemu_test` for it.
- **A QEMU test:** `vtr_qemu_test` with `EXPECT` patterns and `qemu_run.py` flags in
  `ARGS` (its flags are in [tools/test-runner/README.md](../tools/test-runner/README.md)).
  A Python driver test (`add_test` running a script) multiplies its `TIMEOUT` by
  `VTR_TEST_TIME_SCALE` and declares its `build-target:` labels.
