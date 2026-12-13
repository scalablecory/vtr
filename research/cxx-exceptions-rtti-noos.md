# C++ exceptions and RTTI on the no-OS targets

What it would take to let a no-OS composition use C++ exceptions or RTTI, which today the
freestanding profiles forbid ([decision 0004](../design/decisions/0004-error-handling.md),
[REQ-S5](../design/requirements.md), `CLAUDE.md` "Freestanding profiles"). Measured on
the five no-OS targets with small probes; no tree build.

Follow-up: [cxx-exceptions-hot-paths.md](cxx-exceptions-hot-paths.md) measures whether
exceptions shrink vtr's own hot paths, classifies vtr's errors and designs the runtime.

- **Observed:** 2026-12-13, tree at `70318708`. Compilers: Ubuntu clang 20.1.2 (x86-64
  and AArch64 images), g++-14 14.2.0, devkitARM `arm-none-eabi-g++` 16.1.0, xPack
  `riscv-none-elf-g++` 15.2.0. Runtimes: Ubuntu GCC 14.2.0 `libsupc++.a`,
  `libgcc_eh.a` (x86-64); Ubuntu cross GCC 13.3.0 (AArch64); devkitARM 16.1.0
  `thumb/v6-m/nofp`; xPack 15.2.0 `rv32imc/ilp32`. QEMU user mode 8.2.2. LLVM sources
  at tag `llvmorg-20.1.0` (line counts only). Web pages as of the date.
- **Sources:**
  - Itanium C++ ABI, exception handling, <https://itanium-cxx-abi.github.io/cxx-abi/abi-eh.html>
    (levels I and II: `_Unwind_*`, `__cxa_*`, the personality routine and LSDA).
  - ARM EHABI, "Exception Handling ABI for the Arm Architecture" (IHI 0038), sections 5
    to 9 (`.ARM.exidx`, `.ARM.extab`, `__aeabi_unwind_cpp_pr0`).
  - libstdc++ 14 headers: `/usr/include/x86_64-linux-gnu/c++/14/bits/c++config.h:234-236`
    (`_GLIBCXX_THROW_OR_ABORT`), `/usr/include/c++/14/expected:732-757`,
    `optional:107`, `variant:1349`.
  - The toolchain archives themselves: `nm -u` of `eh_alloc.o`, `unwind-dw2-fde-dip.o`
    (x86-64, AArch64), `unwind-dw2-fde.o` (RV32), `unwind-arm.o` (Arm); paths in
    [`run_link.py`](cxx-exceptions-rtti-noos/run_link.py).
  - LLVM `libunwind/src` and `libcxxabi/src` at `llvmorg-20.1.0`, line counts for scope
    (table below); nothing read for design and nothing copied.
  - C++23 [expr.await]/2: an await-expression may not appear in a handler.
  - Zephyr: `lib/cpp/Kconfig` on `main` (`CPP_EXCEPTIONS` "depends on
    !NEWLIB_LIBC_NANO", both options inside `if !MINIMAL_LIBCPP`),
    <https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/lib/cpp/Kconfig>;
    <https://docs.zephyrproject.org/latest/develop/languages/cpp/index.html>.
  - IncludeOS README: "Exceptions and stack unwinding (currently using libgcc)",
    <https://github.com/includeos/IncludeOS>.
  - OSv: libgcc_eh linked into `loader.elf`,
    <https://groups.google.com/g/osv-dev/c/zQJKXzQgN_w> (2013); `_dl_find_object`
    missing after an Ubuntu upgrade, <https://groups.google.com/g/osv-dev/c/pDfgD4SAHxA/m/9Z-Gn4kJAgAJ> (2022).
  - Unikraft: libc++ port "requires libcxxabi, compiler-rt and libunwind",
    <https://lists.xenproject.org/archives/html/minios-devel/2019-04/msg00076.html> (2019-04-04).
  - Linux: "[PATCH 00/45] C++: Convert the kernel to C++" thread, quoting the series:
    "RTTI would bulk the kernel up too much and exception handling is limited without it",
    <https://lkml.iu.edu/hypermail/linux/kernel/2401.1/02451.html> (A. Pinski, 2024-01-09:
    the Darwin kernel's C++ drivers use neither).
  - Fuchsia, "C++ in Zircon", "Not allowed: Exceptions; RTTI and `dynamic_cast`",
    <https://fuchsia.googlesource.com/fuchsia/+/8007eff1d67c0fae6f83c305ddd10602b7a1563c/docs/development/languages/c-cpp/cxx.md>.
  - Rust: `library/unwind/src/lib.rs` (no unwinder for `os = "none"`),
    <https://rust.googlesource.com/rust/+/HEAD/library/unwind/src/lib.rs>; the
    `unwinding` crate, "a pure Rust alternative to libgcc_eh or libunwind",
    <https://github.com/nbdd0121/unwinding>.
  - P0709R4 (Sutter, 2019), <https://www.open-std.org/JTC1/SC22/wg21/docs/papers/2019/p0709r4.pdf>;
    P3166R0 (Baker, 2024-03-16), <https://wg21.link/P3166R0>.
  - K. Estell, CppCon 2024 keynote "C++ Exceptions for Smaller Firmware",
    <https://cppcon.org/2024-keynote-khalil-estell/>; CppCon 2025 "Cutting C++ Exception
    Time by 93.4%", <https://isocpp.org/blog/2025/08/cppcon-2025-cutting-cpp-exception-time-by-93.4-khalil-estell>;
    ACCU 2024 "Reducing Binary sizes in Embedded Systems using C++ Exceptions",
    <https://accu.org/video/spring-2024-day-2/estell>; ACCU 2025 keynote "C++ Exceptions
    are Code Compression", <https://accu.org/video/spring-2025-day-2/estell> (abstracts
    only; the talks were not reviewed);
    `libhal-exceptions` ("Exception runtime library for Cortex M series CPUs",
    Apache-2.0), <https://github.com/libhal/libhal-exceptions>.
- **Reproduced:** yes, on the development machine (8 cores, load 19 to 25 from other
  sessions; sizes do not depend on load). Probes and commands in
  [`cxx-exceptions-rtti-noos/`](cxx-exceptions-rtti-noos/README.md):
  `run_tus.sh` (per translation unit), `run_link.py` (linked runtime, run under
  qemu-user), `heap.sh` (runtime heap use).

## What exception support needs

Four pieces. The compiler emits only the first.

| Piece | What it is | Who provides it |
|---|---|---|
| Tables | `.eh_frame` (DWARF CFI, one FDE per function) and `.gcc_except_table` (the LSDA: call sites, landing pads, catch types) on x86-64, AArch64 and RV32. `.ARM.exidx` and `.ARM.extab` (EHABI) on Cortex-M. `.eh_frame_hdr` is a sorted search table the linker builds (`--eh-frame-hdr`). | The compiler and linker. |
| Unwinder | `_Unwind_RaiseException`, `_Unwind_Resume` and friends: finds the FDE for a PC, interprets CFI to restore the caller's registers, two phases (search, cleanup). Arm: the EHABI unwinder and personality routines `__aeabi_unwind_cpp_pr0/1/2`. | libgcc (`libgcc_eh.a` on Linux, inside `libgcc.a` on bare metal) or LLVM libunwind. |
| Personality | `__gxx_personality_v0`: parses the LSDA, matches the thrown type against catch clauses, picks the landing pad. | libsupc++ or libcxxabi. |
| C++ ABI | `__cxa_allocate_exception`, `__cxa_throw`, `__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow`, `__cxa_get_globals` (per-thread caught stack and uncaught count), `std::terminate`, `std::exception`, `std::exception_ptr`. Catch matching walks `type_info` (`__do_catch`, `__do_upcast`). | libsupc++ or libcxxabi. |

RTTI needs less: a `type_info` object and name per polymorphic class (emitted by the
compiler beside the vtable), the vtables of the `__cxxabiv1` type-info classes
(`__class_type_info`, `__si_class_type_info`, `__vmi_class_type_info`), and
`__dynamic_cast`. All but the per-class objects come from libsupc++ or libcxxabi.
Exceptions use `type_info` objects for thrown and caught types even under `-fno-rtti`.

## What the toolchains' runtimes need from a no-OS image

`run_link.py` links a throw-through-a-destructor-and-catch program against each target's
stock runtime, with no C library, and runs it (natively or under qemu-user). The set of
symbols the runtime asks for is the result (`stubs.c` holds the smallest version of each):

| Target | Runtime | It asks the image for |
|---|---|---|
| x86-64 | GCC 14 `libsupc++` + `libgcc_eh` (glibc build) | `malloc`, `free`, `realloc`, `abort`; glibc's `_dl_find_object` to find `.eh_frame_hdr`; `pthread_once`, mutex and condition calls; `secure_getenv`, `__isoc23_strtoul` (pool tunable); the default terminate handler's `stderr`, `fputs`, `fwrite`, `__sprintf_chk` and the demangler; `__stack_chk_fail`, with the canary read at `%fs:0x28`; its exception state in TLS (`%fs`). |
| AArch64 | GCC 13 cross, glibc build | The same, plus `__getauxval` (outline-atomics start-up), `__stack_chk_guard`, and `std::__throw_out_of_range_fmt` (from libstdc++, not libsupc++). Exception state in TLS (`TPIDR_EL0`). |
| Cortex-M33 | devkitARM 16.1 | `malloc`, `free`, `abort`, `getenv`, `strtoul`; `pthread_key_create`, `get/setspecific` (exception state behind a pthread key) and mutex calls; `__exidx_start`/`__exidx_end` from the linker script. |
| RV32 | xPack 15.2 newlib build | `malloc`, `free`, `abort`, `getenv`; newlib stdio (`_impure_ptr`, `fputs`) for the verbose terminate handler; an explicit `__register_frame_info` call (no program headers to search, and `crtbegin.o` is not linked) and a zero word ending `.eh_frame` (`crtend.o`'s job). Without the terminator the program crashed (SIGSEGV). Exception state is a plain static. |

Every one of them also runs a static initialiser in `eh_alloc.o` that allocates the
emergency pool with `malloc` (and reads `GLIBCXX_TUNABLES`). `heap.sh` measured the bytes:

| Target | Pool at start-up | One throw of a 4-byte object |
|---|---|---|
| x86-64 | 73,728 | 144 |
| AArch64 | 73,728 | 144 |
| Cortex-M33 | 17,408 | 160 |
| RV32 | 800 | 784 (the throw, plus libgcc sorting the FDEs on first use) |

With `malloc` returning null (`eh-noheap`), every target ends in `std::terminate` on
the first throw (devkitARM's handler calls `abort`): the pool itself needs the heap. So the stock runtime breaks three of the project's
rules at once: it needs a general-purpose heap, a global initialiser and TLS or pthread
keys, before the from-scratch rule is even asked. The x86-64 one also faults in a UEFI
image as built today: it reads the stack-protector canary at `%fs:0x28`, and nothing
sets FS (the probe had to set it with `arch_prctl`).

## What it costs

### The runtime, linked

`run_link.py`, linked with `--gc-sections`, bytes. `rc` returns the error as a value (the
project's style); `eh` throws it through a frame with a destructor; `rtti` does one
`dynamic_cast`. Exit 0 means the program behaved correctly.

| Target | Mode | text | eh tables | rodata | data | bss | exit |
|---|---|---|---|---|---|---|---|
| x86-64 | rc | 268 | 0 | 0 | 0 | 24 | 0 |
| x86-64 | eh | 39,321 | 6,848 | 1,920 | 48 | 440 | 0 |
| x86-64 | rtti | 2,167 | 768 | 517 | 48 | 24 | 0 |
| AArch64 | rc | 248 | 0 | 0 | 0 | 24 | 0 |
| AArch64 | eh | 42,596 | 10,208 | 1,432 | 168 | 433 | 0 |
| AArch64 | rtti | 3,660 | 1,312 | 533 | 64 | 24 | 0 |
| Cortex-M33 | rc | 168 | 0 | 0 | 0 | 12 | 0 |
| Cortex-M33 | eh | 9,800 | 956 | 1,016 | 8 | 164 | 0 |
| Cortex-M33 | rtti | 4,808 | 288 | 336 | 12 | 12 | 0 |
| RV32 | rc | 222 | 44 | 0 | 0 | 48 | 0 |
| RV32 | eh | 20,706 | 4,408 | 1,564 | 80 | 212 | 0 |
| RV32 | rtti | 1,530 | 652 | 249 | 52 | 48 | 0 |

The `eh` rows exclude the default verbose terminate handler (replaced in `stubs.c`; it
would add the demangler and stdio) and the emergency pool (heap, above). On Cortex-M,
RTTI alone drags in most of the EHABI unwinder: libsupc++'s own `.ARM.exidx` entries
name `__aeabi_unwind_cpp_pr0`. The Cortex-M and RV32 `eh` text is smaller than x86-64
mostly because their libraries are built for size and without the glibc-specific FDE
cache.

### Per translation unit, in a build that never throws

`run_tus.sh` recompiles real translation units with each preset's exact command (from
its `compile_commands.json`) four ways and sums object sections. `rtti` never changed a
byte: these units define no polymorphic classes, and no `type_info` was emitted.

| Preset | Unit | text, base | text, `-fexceptions` | eh tables added | eh / text |
|---|---|---|---|---|---|
| kvm-x86_64 | `tcp/src/tcp_input.cpp` | 7,088 | 7,088 | 472 | 6.7% |
| kvm-x86_64 | `http/src/parser.cpp` | 14,478 | 14,478 | 1,144 | 7.9% |
| kvm-x86_64 | `web-app/uefi.cpp` (the M1 composition) | 173,744 | 167,484 | 13,692 | 8.2% |
| qemu-aarch64 | `tcp_input.cpp` | 7,008 | 7,008 | 256 | 3.7% |
| qemu-aarch64 | `parser.cpp` | 14,184 | 14,184 | 656 | 4.6% |
| qemu-aarch64 | `web-app/uefi.cpp` | 157,824 | 151,652 | 8,908 | 5.9% |
| qemu-aarch64-kernel | `tcp_input.cpp` | 7,036 | 7,036 | 256 | 3.6% |
| qemu-aarch64-kernel | `parser.cpp` | 16,480 | 16,480 | 664 | 4.0% |
| qemu-aarch64-kernel | `web-app/kernel.cpp` | 174,404 | 166,212 | 9,116 | 5.5% |
| qemu-cortex-m | `tcp_input.cpp` | 4,590 | 4,590 | 144 | 3.1% |
| qemu-cortex-m | `parser.cpp` | 5,982 | 5,982 | 232 | 3.9% |
| qemu-riscv32 | `tcp_input.cpp` | 5,014 | 5,014 | 680 | 13.6% |
| qemu-riscv32 | `parser.cpp` | 6,916 | 6,916 | 1,216 | 17.6% |
| qemu-cortex-m | `mps2-an505/demo/constrained_demo.cpp` (the M3 no-heap coroutine image) | 7,210 | 8,150 | 685 | 8.4% |
| qemu-riscv32 | `riscv32-virt/demo/constrained_demo.cpp` | 8,868 | 10,182 | 2,246 | 22.1% |

Four things stand out.

- The library units' code did not change size: they call nothing that can throw, so
  `-fexceptions` added only tables. The tables are 3 to 8% of code on 64-bit and
  Cortex-M, and 14 to 18% on RV32 (DWARF CFI for compressed code with frequent
  `cm.push`/`cm.pop` is verbose next to EHABI's compact entries).
- The M1 composition's code shrank by 3.6 to 4.7%, because the coroutine bodies
  changed: with exceptions on, each coroutine gets its implicit `catch (...)` calling
  `unhandled_exception()`, destructors are called from landing pads instead of inlined
  on every path, and the inliner chose differently (one `http::connection` coroutine fell
  by 6,244 bytes on x86-64, while seven small destructors became out-of-line functions).
  Code plus tables still grew: +4.3% on x86-64, +1.7% on AArch64 UEFI, +0.5% on the
  kernel image. This is the effect Estell reports for firmware; here it is an inlining
  side effect of clang, not a guarantee, and it would need the footprint tool on whole
  images to claim.
- GCC went the other way on the constrained coroutine images: code grew 13.0% on
  Cortex-M33 and 14.8% on RV32, and with tables 22.5% and 40%. GCC's coroutine
  lowering adds a `catch`, `__cxa_rethrow` and `__cxa_call_terminate` path per
  coroutine, which clang does not. The profile that can least afford it pays most.
- With exceptions on, the composition references `__gxx_personality_v0`,
  `__cxa_begin_catch` and `_Unwind_Resume` even though nothing throws: the runtime is
  linked whenever exceptions are enabled, not when they are used.

### Mixing with libraries built without exceptions

Decision 0004 builds every library `-fno-exceptions`. The `mix-*` modes of
`run_link.py` throw through such a frame (`probe_mix.cpp`, a destructor in a library
function between the throw and the catch):

| Library frame built | Every target |
|---|---|
| `-fno-exceptions`, no unwind tables (vtr's no-OS flags) | `std::terminate` (exit 97; devkitARM's runtime calls `abort`, 99). The unwinder finds no FDE. |
| `-fno-exceptions -funwind-tables` (the Linux default) | The exception is caught, but the library frame's destructor never runs (exit 1). No diagnostic. |

The second row is the dangerous one, and it is the default on hosted Linux, where
x86-64 and AArch64 emit unwind tables even with `-fno-exceptions`. Decision 0004 lets
hosted applications enable exceptions in their own code. A handler or callback that
throws into a compiled library frame (`libvtr_*.a`) would unwind through it and skip
its cleanups: a pool slot not returned, a lock or a cancellation link left set. Header
templates instantiated in the application's own translation unit get its flags, but an
inline function emitted in both an exceptions and a no-exceptions unit is one COMDAT,
and the linker keeps either copy. Mixing is safe only where no exception can reach a
frame built without exceptions.

### Coroutines, interrupts and cores

- **Coroutines contain exceptions already.** With `-fexceptions`, a coroutine body runs
  inside an implicit `try`/`catch (...)` that calls `promise_type::unhandled_exception()`.
  vtr's promises (`coro/task.hpp:32`, `detached.hpp:26`, `when_all.hpp:40`) panic
  there. So an exception never crosses a `co_await` today; it ends the image at the
  coroutine boundary. To propagate across `co_await`, `task<T>` would have to store a
  `std::exception_ptr` (one pointer per promise, plus atomic reference counts in the
  runtime) and rethrow in `await_resume`. A field present only under `__cpp_exceptions`
  makes `task<T>`'s layout depend on a compiler flag: an ODR violation between units
  built with and without it.
- **No `co_await` in a handler** ([expr.await]/2). The per-thread "caught exceptions"
  stack of `__cxa_get_globals` is therefore never live across a suspension, and a
  per-core copy (indexed by the core number the executors already have, decision 0037)
  is enough; no TLS is needed. A throw in progress cannot suspend either: destructors
  cannot `co_await`.
- **Interrupt handlers** must stay `noexcept` and keep being built without exceptions:
  a trap frame has no CFI linking it to the interrupted code, and the ISR files are
  built `-mgeneral-regs-only` without libstdc++ headers. An unwinder that reaches an
  ISR frame must terminate, which "no FDE" already does.
- **Allocation:** `__cxa_allocate_exception` takes the 128-byte header (64-bit; the
  probes allocated 144 bytes for a 4-byte object) plus the object. A fixed per-core
  pool sized to the largest exception type times the deepest nesting replaces the heap;
  exhaustion calls `std::terminate` (the standard allows it).

### Images and linker scripts

- `tools/image-builder/uefi.ld`, `platforms/aarch64-kernel/kernel.ld` and
  `platforms/riscv32-virt/link.ld` discard `.eh_frame*`; `platforms/mps2-an505/link.ld`
  discards `.ARM.exidx*` and `.ARM.extab*`. An exceptions build would keep them in the
  read-only segment and define `__eh_frame_hdr_start`/`__eh_frame_start` (or
  `__exidx_start`/`__exidx_end`) for the unwinder, with `--eh-frame-hdr`. A
  `-nostartfiles` link needs its own `.eh_frame` terminator (shown on RV32).
- **PE conversion** (`elf2efi.py`) needs no change: it maps each `PT_LOAD` to a section
  and accepts only `R_*_RELATIVE` relocations. `.eh_frame` in the M1 unit carried 222
  `R_X86_64_PC32` relocations, resolved at link time; the only absolute word is the
  personality pointer (`DW.ref.__gxx_personality_v0`, `R_X86_64_64`), which becomes a
  `RELATIVE` relocation in a static PIE. `.eh_frame_hdr` is position independent
  (data-relative encodings). No `dl_find_object` exists in an image, so the unwinder
  finds `.eh_frame_hdr` by linker symbols. UEFI boot services play no part.
- **libstdc++ headers** change behaviour with `__cpp_exceptions`:
  `_GLIBCXX_THROW_OR_ABORT` throws instead of calling `__builtin_abort` (so
  `std::expected::value()` throws `bad_expected_access<E>`, `optional::value()` throws
  `bad_optional_access`, `std::get` on a `variant` throws `bad_variant_access`);
  `__try`/`__catch` become real; `std::__throw_*` helpers are called, and those live
  in `libstdc++.a` (`functexcept.cc`), not `libsupc++`. Each thrown standard type also
  needs `std::exception`'s vtable and `type_info`.
- **Platform runtimes** already define `std::terminate` (`uefi-common/src/runtime.cpp:173`,
  `mps2-an505/src/runtime.cpp:121`, `riscv32-virt/src/runtime.cpp:102`). libsupc++'s
  `eh_terminate.o`, which `__cxa_throw` pulls in, defines it too: linking the stock
  runtime means removing the project's definition or a duplicate-symbol error.

## Can the project use libgcc or LLVM libunwind?

Not in the runtime as the rules stand. The unwinder and the ABI layer run inside every
image that enables exceptions, which makes them runtime code, and the from-scratch rule
forbids third-party code there; a decision record covers only third-party development
tools. The stock builds would also need the shims above (heap, TLS or keys, a static
initialiser, glibc's `_dl_find_object`, a canary at `%fs:0x28`), each a rule broken
or worked around. So any option that throws in an image needs an in-tree unwinder and
ABI layer, or an explicit exception to the from-scratch rule from the owner.

Scope of writing them, from what LLVM's general implementations hold (all architectures
and object formats; vtr needs a subset):

| LLVM file (20.1.0) | Lines | What vtr would write |
|---|---|---|
| `libunwind/src/DwarfParser.hpp` | 874 | CIE/FDE and CFA-instruction parser for the opcodes GCC and clang emit (no expressions beyond what AArch64 signal frames need): ~500 |
| `libunwind/src/DwarfInstructions.hpp` | 959 | Apply a row to the register set: ~250 |
| `libunwind/src/EHHeaderParser.hpp` | 183 | Binary search in `.eh_frame_hdr`: ~100 |
| `libunwind/src/UnwindLevel1.c` | 613 | Two-phase raise, resume, forced unwind: ~300 |
| `libunwind/src/Registers.hpp`, `UnwindCursor.hpp` | 5,335 + 3,072 | Register save/restore for x86-64, AArch64 and RV32 only: ~200 C++ plus ~150 assembly |
| `libunwind/src/Unwind-EHABI.cpp` | 1,211 | Cortex-M only: the EHABI bytecode interpreter and `__aeabi_unwind_cpp_pr0/1/2`: ~600 |
| `libcxxabi/src/cxa_personality.cpp` | 1,319 | LSDA parser (call-site table, action chain, type table) and the personality: ~400 |
| `libcxxabi/src/cxa_exception.cpp` | 797 | `__cxa_*`, per-core globals, `std::terminate` path: ~400 |
| `libcxxabi/src/fallback_malloc.cpp` | 304 | Fixed per-core pool: ~80 |
| `libcxxabi/src/private_typeinfo.cpp` | 1,547 | Catch matching and `__dynamic_cast` (single, multiple, virtual inheritance): ~600 |

About 3,000 lines for x86-64, AArch64 and RV32, and 600 more for Cortex-M, before
tests. The LSDA and CFI parsers read image data the image itself produced, not
network input, but a fuzz target for each is cheap and catches table corruption. The
tests need both sides: every CFI opcode the compilers emit, catch-by-base, rethrow,
nested throws in destructors, pool exhaustion, an ISR frame, a no-tables frame.

## Prior art

- **Zephyr** offers `CONFIG_CPP_EXCEPTIONS` and `CONFIG_CPP_RTTI`, both hidden with its
  own minimal C++ library and available only with the toolchain's full libstdc++ or
  libc++ on newlib or picolibc (exceptions not on newlib-nano). The runtime is the
  toolchain's, heap included.
- **IncludeOS** supports exceptions through libgcc, with libc++.
- **OSv** links `libgcc_eh.a` into its kernel; a 2022 Ubuntu upgrade broke programs
  until OSv implemented glibc's `_dl_find_object`, the same dependency found above.
- **Unikraft** ports LLVM's libcxxabi and libunwind with its libc++.
- **Linux** and the **Darwin** kernel's C++ drivers use neither; the 2024 C++
  conversion series left RTTI out as too large, and exceptions with it.
- **Fuchsia's Zircon** forbids exceptions, RTTI and `dynamic_cast` in the kernel.
- **Rust** has no unwinder for bare-metal targets (`os = "none"` uses the dummy
  backend) and defaults them to `panic = "abort"`. Unwinding there means a third-party
  crate (`unwinding`, a pure-Rust replacement for libgcc_eh/libunwind) and an allocator.
- **P0709** (Sutter, "zero-overhead deterministic exceptions") stopped at R4 in 2019
  after Cologne feedback; no later revision or adoption was found. P3166R0 (Baker, 2024,
  static exception specifications) is a different route, at the incubator stage. Neither
  is in C++26; neither helps this decision.
- **Khalil Estell** (CppCon 2024 keynote, ACCU 2024 and 2025) argues that exceptions
  make firmware smaller than errors as values, because the happy path loses its error
  branches, and (CppCon 2025 abstract) that exception handling can be made about 90%
  faster on Arm microcontrollers. His `libhal-exceptions` is a Cortex-M-only runtime,
  marked "not ready for production". The talks' measurements were not reproduced here;
  the M1 unit above shrank too, but by an inlining side effect.

The pattern: projects that run third-party C++ applications (IncludeOS, OSv, Unikraft,
Zephyr's application option) ship the toolchain's runtime with a heap. Kernels written
for themselves (Linux, Zircon) and Rust's bare-metal default refuse unwinding. None
wrote its own C++ runtime except as research (Estell).

## Options

| | Option | Work items (size) | Footprint | Risks | Phase |
|---|---|---|---|---|---|
| a | Stay as is: `-fno-exceptions -fno-rtti` everywhere; errors stay `std::expected` | Record this research (done). Amend decision 0004's hosted allowance with the mixing result: an exception must not reach a library frame; library entry points that call application code (handlers, callbacks) require `noexcept` invocables, checked by `static_assert` in the concepts (S) | None | Applications that want exceptions cannot have them on no-OS targets | Upkeep; the 0004 amendment with the next phase touching `http` |
| b | RTTI only, per composition (`dynamic_cast`, `typeid`) | In-tree `type_info` classes, their vtables and `__dynamic_cast` (M, ~600 lines plus tests); a `VTR_RTTI` composition option (S); a footprint check that images without it carry no `_ZTI` (S) | Measured with libsupc++: 1.5 to 3.7 KB of code on x86-64, AArch64 and RV32 (4.8 KB on Cortex-M with the stock runtime, unwinder included); 30 to 60 bytes per polymorphic class | Every unit that emits a class's vtable must be built `-frtti`, or `dynamic_cast` finds no `type_info`. The project is concept-based, so the demand is low | None needed |
| c | Exceptions per composition on x86-64 and AArch64 (UEFI and kernel images) | In-tree DWARF unwinder, personality, `__cxa_*`, per-core pool and catch matching (L, ~3,000 lines); linker scripts keep tables, `--eh-frame-hdr` (S); a second build of every library on the path with `-fexceptions`, so cleanups run (M, CI time); `task<T>` with `exception_ptr` or a documented "panic at the coroutine boundary" (M); footprint gate for the off case (S) | Runtime ~10 to 20 KB code (estimate, below GNU's 39 to 43 KB, which carries glibc caches); tables +4 to 8% of code; text moved -4% to +0% in the M1 unit | Two library builds per preset; COMDAT mixing if one is missed; a second runtime to keep correct; the from-scratch rule as written allows only this in-tree route | After M5, its own phase or an ad-hoc branch |
| d | (c) on every target, Cortex-M33 and RV32 included | (c) plus the EHABI unwinder (M, ~600 lines) and RV32 register restore (S) | Cortex-M runtime ~5 to 10 KB (GNU: 9.8 KB); RV32 tables 14 to 22% of code; GCC coroutine code +13 to 15% | Flash and RAM budgets of the constrained profile (16 KiB allocator chunks); the pool per core | After (c) |

## Recommendation

Option (a). Exceptions in an image cost an in-tree runtime of about 3,000 lines (L), a
second build of every library so that cleanups run, and 4 to 22% of code in tables
(with GCC's coroutines, 13 to 15% more code on the constrained images), to
replace error handling that `std::expected` already does for every library. RTTI has
no user in the tree. Nothing measured here changes decision 0004's reasons; the
measurements give them numbers.

The mixing result is the one actionable finding: on hosted Linux, where 0004 allows
application exceptions, a throw into a compiled library frame skips that frame's
destructors silently. The small amendment in (a) closes it. If an application needs
exceptions on no-OS later, (c) is the route, with the work items above.

## Open questions for the owner

1. Accept (a) and the decision 0004 amendment (callbacks invoked by library code must be
   `noexcept`, enforced in the concepts)? Or forbid exceptions in hosted applications
   too?
2. Is any application expected to need exceptions or `dynamic_cast` on no-OS (a port of
   existing C++ code, say)? That is the only case for (b) to (d).
3. Would the owner make an exception to the from-scratch rule for the unwinder and ABI
   layer (LLVM libunwind and libcxxabi, Apache-2.0 with LLVM exception), as Unikraft
   did? Without one, (c) and (d) are in-tree work.

## What a whole-image measurement would take

Not done (no tree builds on the shared machine). A preset copying `kvm-x86_64` with
`-fexceptions` in the toolchain file and in `vtr_profile` (`cmake/vtr.cmake:62`),
`uefi.ld` keeping `.eh_frame_hdr` and `.eh_frame` in the read-only segment, and the
runtime stubbed (`__gxx_personality_v0` and `_Unwind_Resume` as panics, since nothing
throws), then `tools/footprint/footprint.py` on `m1_uefi` against the plain preset.
That gives the image-level table and code deltas after `--gc-sections`, and the
coroutine frame sizes the frame pools must hold (frames may grow by the
exception-path state).
