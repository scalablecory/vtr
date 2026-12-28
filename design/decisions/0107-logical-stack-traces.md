# 0107: Logical stack traces: async frames, a trace for every throw, causes

- Status: accepted (the owner, 2026-12-14: hello_web embeds its table; no compiler patches
  or proposals; the rest decided by Claude under the owner's delegation); item 1's
  detached starter, `when_all` child and group child without a header, and item 2's tagged
  join and end links, are auto-accepted (2026-12-21)
- Date: 2026-12-14
- Phase: 13j
- Governs: `libraries/core/coro/`, `libraries/core/throw-trace/`,
  `libraries/core/cxxabi/`, `libraries/io/executor/`, `libraries/net/web/`,
  `libraries/net/http2/`, `libraries/net/http3/`, `libraries/core/core/`,
  `libraries/net/dns/`, `tools/`, `hal/linux/throw-trace-linux/`,
  `cmake/`, `CMakeLists.txt`, `examples/hello-web/`, `tests/hello-minimal/`,
  `tests/freestanding/throw_causes.cpp`, `tests/freestanding/throw_lifetime.cpp`,
  `tests/freestanding/coro_exceptions.cpp`,
  `platforms/uefi-common/src/runtime.cpp`, `platforms/uefi-common/src/frame_names.cpp`,
  `platforms/web-host/`, `platforms/aarch64-kernel/`, `platforms/aarch64-uefi/`,
  `platforms/x86_64-uefi/`, `platforms/hyperv-x86_64/`, `platforms/rpi-3b/`,
  `platforms/rpi-zero-2w/`, `platforms/mps2-an505/`, `platforms/riscv32-virt/`,
  `platforms/rp2350-gpsdo-hat/`, `platforms/rp2350-pico2/`

## Context
Decision 0105 captures a machine trace at every throw (`--wrap=__cxa_throw` in a program
that opts in, matched to the caught object by address). The owner asked (2026-12-14) for a
*logical* stack trace: the `co_await` chain as well as the machine frames, for every throw
and not only the ones vtr raises, flowing through coroutines with nothing added at throw
or call sites; and for the exception model to be the best available, not a compromise.

A throw in a coroutine resumed by the executor has a machine stack of the executor's loop
and one resume function: who awaited whom is in the coroutine frames, not on the stack.
Clang also elides awaited task frames into their callers (decision 0096, E7), so any
per-frame record must survive elision. The research is
[research/exception-traces.md](../../research/exception-traces.md), with its probes in
`research/exception-traces/`.

## Alternatives
- **Where the parent link lives.**
  - A new pointer per frame (folly's `AsyncStackFrame`: parent, return address, root; 24
    bytes): code and bytes in every frame.
  - The continuation the promise already stores (chosen): `vtr::task`'s
    `continuation` is the awaiter's frame. A walk needs the awaiter's promise to be an
    async frame at a known offset, which holds when every vtr promise starts with one
    header and only such promises may await a vtr task (a `static_assert`). Zero bytes
    and zero instructions.
  - Tagging foreign awaiters in bit 0 of the continuation (probe variant 1): a mask at
    every final suspend and an OR at every await. Not needed once foreign awaiters are
    refused at compile time.
- **How a walk knows the running coroutine.**
  - Nothing tracked: the chain is attached where the exception first leaves a coroutine
    (`unhandled_exception` knows its promise). Free on the success path, and every
    exception that crosses a coroutine boundary (all of a handler's) gets its chain; but
    a throw caught in the coroutine that threw, a panic, `std::terminate`, a debugger and
    a profiler see none.
  - Executor-set roots (folly's thread-local `AsyncStackRoot`): one store per dispatch,
    but each of the tree's 41 direct `resume()` sites (completions, simulated devices)
    would need it, and a stale root names a frame that is no longer running (probe
    variant 4 named a parked waiter as the thrower's frame).
  - Per-frame enter and leave (chosen for the full tier, probe variant 5): every await of
    a vtr coroutine enters its frame on resume (saving the frame that was current) and
    restores that frame on suspend, through the promise's `await_transform` and the
    task's own awaiters. Self-contained in `coro`: no executor or device changes, and
    correct when one coroutine resumes another inline.
- **Where the record lives.** A ring keyed by the thrown object (0105, folly's process-wide
  map): a record can be overwritten while its exception is alive. Beside the exception
  (P2370 and Boost.Stacktrace store the trace with the exception): an image's pool has a
  fixed number of slots per core, so one record per slot lives exactly as long as its
  exception; on Linux, folly's trick of replacing the thrown object's destructor in
  `__cxa_throw` frees a record when its exception dies.
- **Capturing every throw on Linux.** `--wrap` plus `-static-libstdc++` (0105 item 5: +225
  KB in hello_web); ELF interposition (a `__cxa_throw` defined in the program, the real
  one from `dlsym(RTLD_NEXT)`), which this machine's libstdc++.so honours for its own
  throws (probe: `vector::at`'s throw is seen, GCC 14 and Clang 20); capture at the
  handler search (P2490: zero cost until a handler asks, but a rethrow truncates the
  trace and coroutine rethrows lose it).
- **Names in an image.** Embedded symbol table (web_app_uefi: 512 functions, 65 KB of
  mangled names, 31 KB front-coded); the build id and an offline symbolizer (zero bytes);
  DWARF in the image (larger still).
- **The co_await site in each frame.** A return address from a noinline `await_suspend`
  (+8 bytes per frame, +8 instructions per task await, exact line with debug info);
  `std::source_location` per await site (no call, but rodata per site); none (the
  function only).

## Decision
- **1. One async frame header**: every promise type in vtr (`task`'s,
  `web::handler_task`'s, the executor's spawn wrappers') derives first from
  `vtr::async_frame`, whose members are the continuation and the stored exception, the two
  words `task`'s promise holds today. A detached starter, which nothing awaits and which
  holds no failure, has no header (auto-accepted amendment, 2026-12-21: the header cost
  every program two words and their stores in each starter frame): its promise's only
  member, in the continuation's place, is the frame of the task it runs, and the walk
  (item 2) ends at a continuation leading back to the frame it came from. A `when_all`
  child has none either (auto-accepted amendment, 2026-12-21: the header cost every
  program two words per child frame, a store per child at the await and a release at
  destroy): its promise's only member, in the continuation's place, is the address of the
  `when_all`'s shared state with its low bit set, the state's first members are the
  children left and the parent, and the child moves its task's exception into the state
  without a rethrow, so it calls no boundary. A group child (dns's race children, which
  their connect starts and never awaits) has none either (auto-accepted amendment,
  2026-12-21: the header cost every program two words per child frame and a
  store-then-move at its boundary): its promise's only member, in the continuation's
  place, is its group's address with its second bit set (`async_end_tag`), where the walk
  ends, and what its own body lets escape is stored into the group's slot through
  `vtr_coro_store_exception`, the plain boundary's code under a name the capture does not
  wrap. So a throw in a task the child awaits records the task and the child, as before; a
  throw made in the child's body records no chain at the child (its resume function is in
  the machine trace), and the connect's rethrow gives it the connect's chain. A promise's
  alignment is at most 16 (asserted), so on GCC and Clang the header sits 16 bytes into
  the frame, after the resume and destroy pointers, and a frame address and its header
  convert both ways with no table. A vtr task may be awaited only from a coroutine whose
  promise derives from `async_frame` (asserted at compile time).
- **2. The link is the continuation**: the walk from a frame follows its continuation
  until the no-op coroutine, null, or a link back to the frame it came from (a starter's);
  a link with its low bit set (a `when_all` child's; a frame address is pointer-aligned)
  names a join's state, and the walk goes on from the parent the state holds; a link with
  its second bit set (a group child's) ends the walk.
  A frame is named by its destroy pointer (the second word; the resume word is null once
  GCC enters `unhandled_exception`, and Clang's elided frames carry their `.cleanup`
  there): symbolized to the coroutine's function. Elided frames keep their own header, so
  the chain is the same with and without HALO.
- **3. The boundary capture (always, when traces are linked)**: the header's second
  member is the promise's stored exception, and the out-of-line function every
  `unhandled_exception` already calls with that member's address becomes an `extern "C"`
  function in `coro`'s library, which `vtr::throw-trace-capture` wraps (the same link
  option as 0105 item 5). The wrap subtracts the member's offset to reach the header,
  finds the exception's record and, if it has no async part yet, walks from that frame.
  A program without the capture runs the same call with the same argument as today:
  nothing is added.
- **4. The full tier (`VTR_ASYNC_FRAMES`, a build option)**: a per-core `current` async
  frame; every await of a vtr coroutine saves `current` into its frame's `outer` and sets
  itself on resume, and restores `outer` on suspend (through the promise's
  `await_transform` for foreign awaiters, and in `task`'s, `when_all`'s and the final
  awaiter's own `await_suspend` and `await_resume`; the task's awaiter is passed through
  unchanged, `coro_await_elidable_argument`, so HALO still applies). The capture at
  `__cxa_throw` then walks from `current`, and so do the panic handler, the terminate
  handler, the debugger scripts (item 9) and a sampling profiler. Two words per frame and
  a load and two stores per await (Evidence); it is a build-wide option because the bookkeeping
  is inline code in every coroutine, and a per-program choice would give one inline
  function two bodies. Off, it is absent: no field, no store (a footprint gate shows
  `coro`'s frame and await code identical to a build without it). Per core: a global on
  single-core images, `thread_local` on Linux, the core's base register on multicore
  images (a hal piece to add).
- **5. The await site, with the full tier**: the task's awaiter records
  `__builtin_return_address(0)` from a noinline `await_suspend` in the awaited frame (one
  more word), so each async frame prints the function and line of its `co_await`.
- **6. Records live as long as their exception**: in an image one record per exception
  slot per core, indexed by the slot (`cxxabi` names a thrown object's slot; a dependent
  exception names its primary's), so no later throw overwrites a live exception's trace;
  on Linux a bounded table whose entry is freed by a destructor trampoline installed in
  the wrapped `__cxa_throw` (the original destructor kept in the entry), overflowing to
  "trace dropped" counted, never to a wrong trace. This replaces 0105's "a record older
  than four throws is gone".
- **7. Linux capture by interposition**: the capture target defines `__cxa_throw` and
  `__cxa_allocate_exception` in an object linked into the opted-in program, calling the
  library's through `dlsym(RTLD_NEXT)`, instead of `--wrap` and `-static-libstdc++`. A
  test throws from inside libstdc++.so (`vector::at`) and checks its trace, so a
  libstdc++ built with `-Bsymbolic` fails loudly. Images keep `--wrap` (cxxabi is
  static).
- **8. Causes**: `std::throw_with_nested` and `std::nested_exception` work in images
  (cxxabi), and the trace printer walks the nest: each cause with its own machine and
  async trace ("caused by"). An application or a conversion boundary (decision 0096 item
  17) may wrap; library code keeps one exception per failure (a nest holds a pool slot
  per level).
- **9. Debugging**: gdb and lldb commands (`vtr-bt`) print the async chain from the
  current frame (item 4) or from any coroutine handle (items 1 and 2), on Linux and through
  QEMU's gdbstub. They read only the header layout of item 1.
- **10. Names in an image**: every image carries a build id; `tools/` gains an offline
  symbolizer that reads a page, a serial log or a panic and names each address with
  function and line from the image's ELF. Every no-OS VM image (x86-64 and AArch64)
  shows names itself by default, hello_web first: it links an embedded, front-coded
  function table (`TRACE_NAMES`, measured and gated), so with item 4's full tier a VM
  image gets the same exception experience as a Linux build (the owner, 2026-12-14).
  Microcontroller images use the build id and the symbolizer unless one opts in.
- **10a. Amendment: a frame's class** (proposed, 2026-12-16; the owner asked for the
  application's frames to be shown apart from the platform's). The name table classes
  each function as the application's or the platform's, and the error page marks the
  application's (a `*` after the frame number, shaded in HTML) and mutes the platform's,
  under a legend. The class comes from the image's debug information at link time: a
  function is the application's when the file that declares it (DWARF's declaration
  file, read by `llvm-symbolizer-20 --verbose`) is one of the application's sources,
  which `vtr_app` passes down (`APP_SOURCES`, `elf2efi.py --app-sources`); it is a bit
  in the function's row (bit 31 of its name index), and a header flag says the table is
  classed. A frame no function holds is the platform's. An image built with sources
  that cannot be classed (no symbolizer, no debug information, no function declared in
  any source) fails its build, rather than show every frame as the platform's.
  Alternatives: the object a function came from (the link map, or the symbol table's
  file entries) is wrong for C++, since every library template the application
  instantiates (the router over its route table, `raise<K>`) is compiled into the
  application's object; a naming rule (a namespace for the application, or `vtr::`
  meaning the platform) asks the application to follow a convention and misses its
  instantiations of library templates the other way; a rule the composition passes (a
  predicate over names) is the same rule moved, and costs code in every image. The
  page asks its symbols for a frame's class through an optional `origin_at`
  (`web::frame_origin`); a source without one, or with an unclassed table, marks
  nothing and prints no legend. Hosted builds (the Linux process and the twins) get the
  same table, names and classes, by route (C) of phase 12g's "The Linux process and the
  twin name a coroutine's frames" (proposed, 2026-12-16): after the link,
  `trace_names.py --append` (CMake's `vtr_trace_names`, which `vtr_app`'s TRACES runs on
  the Linux process and a twin runs on its test binary) writes the table after the
  executable's last byte, its offsets from the ELF header (`__ehdr_start`), then an
  8-byte footer (the size, `VTRN`; `name_table::appended_at`); throw-trace-linux's
  `appended_names` maps it from `/proc/self/exe` at the first lookup, and
  `web_host::hosted_symbols` asks it first and `dladdr` for what it does not hold (the
  shared libraries' frames). No address moves and no new ELF parser runs in the program.
  Rejected: (A) a `.symtab` reader in the program, a second ELF parser to fuzz, which
  cannot class (that needs the debug information) and names frames unlike the image.
  `strip` and `objcopy` drop the appended bytes; the page then names by `dladdr` alone.
  Amended (2026-12-25, phase 12q): the HTML page folds the platform's frames and shades
  the application's, without a legend; the `*` is the text's. "Caused by" (item 8) is the
  console's wording; the page says "while handling".
- **11. Joins and cores**: `when_all` and `task_scope` keep the first exception and count
  the rest (decision 0096 item 16), and keep each dropped failure's type, code and trace
  as values in a bounded list the first one's record points to ("also failed"). A
  cross-core completion's value carries an origin token (core, record sequence) that the
  requester's raise links as a cause, resolved while the remote record lives.

### Amendment to decision 0096 (accepted with this record)
The model stands: table-based C++ exceptions with RTTI everywhere, values for outcomes and
line-rate input (the research's section 7 compares the alternatives). It gains:
- item 5 adds: an exception's trace (machine frames, async frames, causes) flows with it
  through every `co_await`, `when_all` and `exception_ptr` rethrow, with nothing at throw
  or call sites (this record's items 1 to 6);
- item 11 adds: a conversion boundary or an application may wrap a failure with
  `std::throw_with_nested`; library code does not (item 8 above);
- item 16's "nothing is thrown across cores" adds the origin token of item 11 above.

## Consequences
- hello-web's error page shows `fail()` and its awaiters up to the connection task on
  Linux, in the twin and on QEMU, with names on QEMU from the embedded table.
- The boundary capture costs nothing on the success path in every build; the full tier
  costs two words in a frame (three with the await site) and, measured on the probe at
  -O2, 5 to 8 instructions per leaf await and 18 to 20 per task await (about 8 more with
  the site), plus 54 to 88 bytes of code per leaf await site and 98 to 148 per task
  await site. Its CMake default is off for every hosted build, so a library configured
  alone pays nothing for it. It is on in the Linux development presets (linux-gcc,
  linux-clang, the sanitizer presets, linux-fuzz, linux-coverage, linux-fma and
  linux-aarch64, through `CMakePresets.json`), the simulated twins, which build under
  them, and by default in the no-OS VM images (x86-64 and AArch64:
  the owner, 2026-12-14, wants them to get the full exception experience, so their
  traces show the whole `co_await` chain, names included). The microcontroller presets
  keep it off by default and may opt in per image. It stays a build option: a build
  that turns it off pays nothing.
- A vtr task can no longer be awaited from a foreign coroutine type; the two tests that
  define one (`sync_test`'s `manual`, `executor_test`'s) derive their promise from
  `async_frame` or stop awaiting tasks.
- The design works with the compilers as they are (the owner, 2026-12-14: no compiler is
  patched and no feature is proposed to a compiler project). Two things only a compiler
  could give are therefore out of scope: the running coroutine's frame in the machine
  frame record (Swift's async frames), which would remove item 4's stores; and
  propagation that skips the rethrow per frame (decision 0096 item 5) when no handler
  encloses an await. The rethrow per frame stays the dominant cost of a failure through
  a chain, measured in 13j's E11. Revisit only if a released compiler offers either.

## Evidence
- 2026-12-14, `research/exception-traces/async_trace_probe.cpp` (`run.py`), GCC 14 and
  Clang 20 at -O2, callgrind instruction counts (independent of the machine's load, 14):
  the chain `read_request` ← `handler` ← `join` ← `connection` walked from a throw resumed
  from the executor, the machine trace showing only `read_request`'s resume function and
  the loop; one frame allocated for the whole chain under Clang (HALO) and five under
  GCC, the walk the same on both. Per await (baseline, then variant 5): child task 62 to
  82 instructions (Clang), 259 to 277 (GCC); leaf 5 to 10 (Clang), 8 to 16 (GCC).
  Frames: Clang's chain 336 to 392 bytes, GCC's 464 to 536. Only variant 5 gave the right
  chain after one coroutine resumed another inline; variant 4 (a root the dispatcher
  clears) named the parked waiter instead. Per throw: 62,623
  instructions without capture, 80,713 with the machine trace, +130 to +263 more for the
  async walk (one throw and four rethrows through awaits and a join).
- 2026-12-14, `research/exception-traces/interpose_probe.cpp`: a `__cxa_throw` defined in
  the program sees libstdc++.so's own `vector::at` throw on GCC 14 and Clang 20 (Ubuntu's
  libstdc++.so.6, not `-Bsymbolic`).
- 2026-12-14, item 7 built (`hal/linux/throw-trace-linux`: `--defsym=__cxa_throw=
  __wrap___cxa_throw` and the allocation's, exported, the `__real___` ends through
  `dlsym(RTLD_NEXT)`): `throw_trace_linux_test` (7 cases, `vector::at`'s and
  `bad_alloc`'s throws from inside libstdc++.so traced) and `throw_trace_test` on
  linux-gcc, linux-clang, linux-asan and linux-tsan (compiler-rt's in-executable
  `__cxa_throw` interceptor kept in the path). `llvm-size` text of hello_web, main against
  this: linux-gcc 747,061 to 522,588 (-224,473), linux-clang 501,719 to 276,787
  (-224,932).
- 2026-12-14, `build/kvm-x86_64/vtr/web-app/web_app_uefi.elf`: 299,123 bytes of text, 512
  function symbols, 65,437 bytes of mangled names, 31,244 front-coded.
- 2026-12-15, item 10 built for hello_web (kvm-x86_64, 1,571 functions): front-coded
  names, mangled 83 KB, demangled in full 107 KB (one name is 28,516 bytes of template
  arguments), demangled with template arguments as `<...>` and parameters as `()` or
  `(...)` 23 KB (chosen: readable on a page, the full name and line are the
  symbolizer's). The table (rows of start, size and name index, 12 bytes per function)
  is 48,571 bytes; its reader and the page's symbols add 1.3 KB of text, the panic's
  image line and walk 1.4 KB to every VM image (`footprint.py diff --symbols`).
- 2026-12-15, items 1 to 3 against main, kvm-x86_64 `hello_minimal` (no capture): .text
  +1,477 bytes, of which the panic's line and walk are 1,410 (item 10); the boundary call
  `vtr_coro_keep_exception(&failure)` is the size `keep_current_exception` was (75), every
  coroutine's resume function unchanged but `exec::run` and `run_detached` (+16 each). An
  earlier form passing the frame as a second argument grew each coroutine's resume by 7
  to 48 bytes, hence item 3's one-argument call.
- 2026-12-16, item 10a against main, kvm-x86_64 (`footprint.py diff --symbols`):
  `hello_minimal` +0 (no name differs); `hello_web` .text +528 bytes, of which the page's
  marks are 696 (`frame_start` +482, `write_error_page` +214), the table's class reader
  `application_at` 99, `image_symbols::origin_at` 85, and `/fail`'s new chain
  (`take`, `ship`) replaces `stocked` (-647). The table grows by nothing: the class is
  bit 31 of a row's name index and a flag in the byte the header's block size no longer
  uses. `hello_web.efi` is 1,250,304 bytes (+1,024, after main's link-local).
