# 0210: Building for Windows, and testing on it

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `cmake/toolchains/windows-x86_64.cmake`, `cmake/toolchains/catch_on_stack.cpp`,
  `cmake/vtr.cmake`, `cmake/registry.json`, `CMakeLists.txt`, `tools/testing/`,
  `tools/tidy_profiles.py`, `hal/windows/allocators-windows/`,
  `hal/windows/audio-effect-windows/`, `hal/windows/gheap-windows/`, `hal/windows/iocp/`,
  `hal/windows/ioring/`, `hal/windows/iphelper/`, `hal/windows/log-windows/`, `hal/windows/random-windows/`,
  `hal/windows/rio/`, `hal/windows/secrets-windows/`, `hal/windows/x509-windows/`, `hal/windows/dns-windows/`,
  `libraries/core/core/`, `libraries/core/coro/`, `libraries/core/buffer/`,
  `libraries/core/time/`, `libraries/io/executor/`,
  `platforms/web-host/`

## Context

The Windows I/O backends (phase 13g) need a compiler, a C++ library and a place to run
tests. The owner chose Clang with the Microsoft ABI on 2026-12-11, with Wine for daily
work and a Windows VM as the authority. Since then the work moved to the owner's Windows
PC, where the tree lives in WSL2: Linux programs build it, and Windows is one `.exe` away.

## Alternatives

1. Visual Studio's own Clang and CMake, on Windows. A second checkout, a second set of
   tools, and none of the tree's scripts.
2. MinGW-w64: libstdc++ again, so less to port, but not the ABI or the library Windows
   programs use, and it would not be the second standard library the plan asks for.
3. Clang 20 from Linux, the one the tree already pins, with Microsoft's headers and
   libraries read from where Visual Studio's Build Tools installed them.
4. As 3, with the headers copied into the Linux file system: faster to read, but a copy
   of licensed files to keep current, and the SDK's headers then need a case overlay.

For running: Wine (a model of Windows, without Registered I/O or I/O rings), a VM, or the
PC itself through WSL's interop.

## Decision

- **1. Clang 20, the Microsoft ABI, Microsoft's library.** The preset is `windows-clang`,
  the target `x86_64-pc-windows-msvc`, the linker lld. It is alternative 3. The first
  versions used are the MSVC 14.37 tools and the 10.0.22621 SDK.
- **2. A machine's paths stay on the machine.** The toolchain file takes
  `VTR_WINDOWS_VC_ROOT`, `VTR_WINDOWS_SDK_ROOT` and `VTR_WINDOWS_SDK_VERSION` from the
  cache or the environment, and otherwise the newest version of each under a mounted Windows
  drive. Nothing is downloaded, installed or copied.
- **3. `[[no_unique_address]]` keeps its meaning by a definition on the command line.**
  The Microsoft ABI ignores the standard attribute and honours
  `[[msvc::no_unique_address]]`. Every vtr library therefore defines, for itself and its
  users, `no_unique_address` as `msvc::no_unique_address` on Windows, and
  `_ALLOW_KEYWORD_MACROS`, without which Microsoft's library refuses such a macro. A macro
  of our own at each of the 138 uses would do the same with an edit to 38 headers.
- **4. The static, release C runtime** in every build type. A program needs no
  redistributable, and the debug runtime answers a failure with a dialog box, which hangs
  an unattended test.
- **5. Tests run on Windows itself**, started from WSL by ctest like any other. This PC
  stands in for Wine and for the owner's VM: it is the system the VM would have run, so
  what passes here has passed on Windows, on the one build that is installed. A test that is
  killed at its timeout leaves no process behind. Tests bind to loopback only.
- **6. A panic is tested in a second process, without `fork`.** Windows has none, so
  `vtr/testing/panics.hpp` starts the test program again and lets it run the same case up
  to the same call. A case must therefore reach its child calls in the same order each
  time it runs.
- **7. The registry lists what builds for Windows** (`components.windows` in
  `cmake/registry.json`), so a component joins when its tests pass there. A component that a
  listed one needs comes as a library alone, without its tests. A test, example or benchmark
  that needs a Linux backend is left out by the build helpers, and so is a test program that
  does not compile there: `windows_unported_tests` names each with its reason.
- **8. Symbol checks stay on Linux.** A Windows program has no symbol table and its object
  files give no sizes, so a footprint check would pass without looking at anything. The
  helpers register none, and the ones that components register by hand are disabled.
- **9. A compiler plugin keeps two kinds of slot on the stack** that Clang moves to a
  coroutine's frame when it compiles for Windows, with no warning.
  - A caught object's. Clang before 22.1.7 can inline a function that catches a named
    exception into a coroutine and move the handler's slot, which holds the object or a
    pointer to it. Windows' unwinder does not look there, and the handler reads garbage
    (llvm/llvm-project#186728; the fix is in 22.1.7 and not in 22.1.6).
  - The returned object's. `get_return_object` writes to the frame, and the caller gets what
    the frame holds after it was freed, or, when the promise has
    `get_return_object_on_allocation_failure`, a slot nobody wrote. Inlining
    `get_return_object` hides it in optimized builds. No Clang we know of is free of it:
    `bug-reports/clang/001-coroutine-return-object-lost/README.md` has the evidence.
  - `cmake/toolchains/catch_on_stack.cpp` marks both, before any inlining, with
    `coro.outside.frame`, which Clang 20's coroutine splitter obeys. No library is edited.
  - The mark says that a slot is not needed across a suspension. The returned object's is
    used only until the coroutine first returns to its caller. A caught object's is used
    only inside its handler, C++ allows no `co_await` or `co_yield` in a handler, and a
    function inlined with its handler cannot suspend its caller. The object of a handler
    that catches by reference is on the thrower's stack until the handler ends. A
    `std::exception_ptr` is a variable of its own, unmarked, which may live on the frame.
    LLVM's fix keeps the same handlers' slots off the frame.
  - The plugin then checks the finished code. A handler whose object is not on the stack,
    or a caught object's slot read or written in a function without its handler, fails the
    compile and is named with its function and line. It sees all that the preset compiles,
    templates included, and nothing compiled elsewhere, such as Microsoft's libraries. It
    does not check returned objects: `catch_on_stack_test` runs an optimized program whose
    `get_return_object` is out of line.
  - The toolchain file builds it at configure with the compiler that loads it, against LLVM
    20's development headers, which only this preset needs. A plugin that does not build or
    load ends the configure.
  - Whoever builds a vtr library for Windows with another toolchain file gets an error from
    `vtr/core/panic.hpp` with every Clang. Defining `VTR_CATCH_ON_STACK` overrides it and
    makes both defects the builder's own responsibility. Marking a `get_return_object`
    `[[gnu::always_inline]]` is no cure: the object is still lost at `-O0`.
- **10. A program's main thread gets Linux's 8 MiB of stack,** reserved and not committed.
  Windows' 1 MiB ends `http2_heads_test` and `tls_stream_test`, which keep a server and a
  client of about 1 MB in one frame. The libraries themselves need no such stack.

## Consequences

- One tree, one set of scripts, two systems: `check.py test -p windows-clang` is all a
  change needs. A machine without the Build Tools cannot configure the preset. The tools
  still read its test names there, and lint names the Windows sources it left unchecked.
- Clang's frontend with Microsoft's library is a second reading of every header, and has
  already found code that relied on libstdc++ alone.
- The plugin is tied to LLVM's internal interface: a new Clang version may need it changed.
  It goes when a Clang has neither defect; `catch_on_stack_test`'s programs show that.
- The static runtime means a program and a DLL would each have their own heap. The tree
  builds no DLL.
- Revisit item 5 when a Windows version other than this PC's matters.

## Evidence

All on 2026-12-22, on the PC (Windows build 26300, WSL2).

- A source that includes Windows.h compiles in 2.9 s with the headers read over
  `/mnt/c`, links in 0.4 s and runs in 0.06 s.
- An empty member marked `[[no_unique_address]]` leaves its class at 16 bytes, and
  `[[msvc::no_unique_address]]` at 8.
- A sleeping Windows program started under `timeout` was gone from the task list one
  second after SIGTERM and after SIGKILL. So was a test whose child process slept: the test
  program and its children share a job object that ends with it.
- Item 9: a 60-line program that catches `const fail&` in an always-inlined function
  crashes when a coroutine calls it, at `-O0`, and is right with the plugin. In
  `async_io_legacy_test.cpp`, 11 of 72 handlers had their object off the stack, and none
  with the plugin. `async_io_test` crashed without it and passes with it, its sources
  unchanged. The three async-io programs compared have the same size either way, and the
  build took 15.0 s both ways.
- Item 9, the returned object: built at `-O0`, `coro_test`, `async_io_test` and
  `async_io_adapter_allocation_test` crashed when `start_detached` resumed the handle it had
  got, and pass with the plugin. A 20-line program without vtr fails at `-O0`, and at `-O1`
  and `-O2` with `-fno-inline`. Microsoft's compiler 19.37 is right at every level, as are
  Clang 20 and GCC 14 on Linux, also under ASan and UBSan.
