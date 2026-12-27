# throw-trace

Status: experimental (0.1.0). Decisions 0105, 0107 (items 1 to 8 and 10), 0230 and
0257.

Names: target `vtr::throw-trace` (and the opt-in `vtr::throw-trace-capture`), include
`<vtr/throw_trace/...>`, namespace `vtr::throw_trace`.

The stack trace of a thrown exception, captured where it was thrown and found again by
the catch. The capture replaces the C++ runtime's throw at link time (the linker's wrap in
an image and on Windows, ELF interposition on Linux), so it sees every throw (a
`vtr::raise`, an application's own `throw`, the standard library's), and only a program
linked with `vtr::throw-trace-capture` has it: every other program, and `vtr::raise`
itself, holds nothing of it. `print` writes a trace with its functions, files and lines; a
record itself holds return addresses, which web's error page names its own way (decision
0105). [USAGE.md](USAGE.md) shows it in use.

- `print` writes an exception, its trace, its causes and the tasks that waited, to
  standard error, a board's console or a callable. `print_uncaught` does it for an
  exception that ends the program.
- A trace per throw, the frame that threw first, taken with the Itanium ABI's
  `_Unwind_Backtrace` (libgcc on Linux, `libraries/core/unwind` in an image) or the
  system's own walk on Windows.
- `find` matches by the thrown object's address, exactly: an exception allocated where an
  earlier one was forgets the earlier record.
- Rethrows (`throw;`, `std::rethrow_exception`, a copied `std::exception_ptr`) show the
  original throw; an exception never thrown (`std::make_exception_ptr`) shows none.
- Records follow exception lifetime: per-primary-pool-slot storage in images, and on Linux
  and Windows a shared table that grows. Later throws cannot overwrite a live record.
- The awaited part (decision 0107 items 1 to 3): when the exception first leaves a vtr
  coroutine's body, the coroutines awaiting it, outward, each by the function that names
  it (its destroy function), up to sixteen.
- Causes (decision 0107 item 8): `cause_of` walks the nest `std::throw_with_nested`
  builds, from an exception to the one it was thrown in place of, each with its own
  record; `made_around` names a nest by the class it was made around, not the runtime's
  `std::_Nested_exception<T>`.
- An image's embedded name table (`TRACE_NAMES`, decision 0107 item 10): the reader of the
  front-coded function and type names `tools/image-builder/trace_names.py` writes into an
  image that refers to it, so the image names its own frames with no tool, and tells the
  application's functions from the platform's (item 10a); a hosted program's table is
  appended to its file, after a footer `name_table::appended_at` places
  (throw-trace-linux's `appended_names` reads it).
- A table of source lines after the name table (`line_table`), for a program that asks for
  it: each call's file and line, and the functions inlined there. A web application's has
  only its own calls, with the text of their source lines when its error page shows them.

API: `vtr/throw_trace/print.hpp` (`print`, `print_uncaught`); `vtr/throw_trace/trace.hpp`
(`record`, `find`, `counters`); `vtr/throw_trace/lines.hpp` (`line_table`);
`vtr/throw_trace/names.hpp` (`name_table`: `open`, `open_at`, `function_at`, `type_at`,
`classed`, `application_at`) and `vtr/throw_trace/causes.hpp` (`cause_of`, `cause`,
`made_around`), which need no capture. To opt in, call `vtr_throw_trace(TARGET)` in CMake,
which links `vtr::throw-trace-capture` and gives the program its names and lines; or link
the capture alone (`vtr_app(... TRACES)` does for a web application). It adds
`-Wl,--wrap=vtr_coro_keep_exception` (coro's boundary, `src/awaited.cpp`) everywhere. In
an image it adds `-Wl,--wrap=__cxa_throw,--wrap=__cxa_allocate_exception`; on Linux it
links `hal/linux/throw-trace-linux`, which makes the program's own `__cxa_throw` and
`__cxa_allocate_exception` the capture's and calls libstdc++.so's through
`dlsym(RTLD_NEXT)`, so the throws inside the standard library reach the capture too. On
Windows it links `hal/windows/throw-trace-windows`, a capture of its own. A program that
calls `find` without it fails to link
(`undefined symbol: __real___cxa_allocate_exception`, or `find` itself on Windows) rather
than finding no trace.

Examples: `examples/throw_trace_example.cpp` (a throw of the standard library, caught),
`examples/throw_trace_uncaught.cpp` (one that nobody catches) and
`examples/throw_trace_awaited.cpp` (one in a coroutine). `examples/bakery/CMakeLists.txt`
is the first as a project of its own, which `consumer_traced` builds.

Untrusted input: a name table, an appended one's footer and a line table
(`throw_trace_names_fuzz`, `throw_trace_lines_fuzz`).
Footprint gate: `throw-trace_footprint`.

## Files
- `include/vtr/throw_trace/print.hpp`: `print` and `print_uncaught`, and the form of what
  they write.
- `src/print.cpp`: the text, the same on every system.
- `src/uncaught.cpp`: `print_uncaught`, an archive member of its own.
- `include/vtr/throw_trace/printer.hpp`: between the text and the system, which takes the
  exception apart, names an address and takes a line; not for applications.
- `src/places.cpp`: the names of addresses and types from the tables in the program (Linux
  and images); `src/image.cpp`: where an image has them, and its console. Linux's is
  `hal/linux/throw-trace-linux/src/program.cpp`, Windows'
  `hal/windows/throw-trace-windows/src/places.cpp`.
- `include/vtr/throw_trace/lines.hpp`, `src/lines.cpp`: `line_table`, the reader of the
  source lines.
- `include/vtr/throw_trace/trace.hpp`: the record, its limits, `find` and the counters.
- `src/capture.cpp`: `__wrap___cxa_throw`, `__wrap___cxa_allocate_exception`, the storage
  and `find`; `detail::attach_awaited`, the awaited part's writer. Windows has its own
  (`hal/windows/throw-trace-windows/src/capture.cpp`).
- `include/vtr/throw_trace/attach.hpp`: `attach_awaited`'s declaration, between the two
  captures and awaited.cpp; not for applications.
- `src/awaited.cpp`: `__wrap_vtr_coro_keep_exception`, the coroutine boundary's capture:
  an archive member of its own, so only a program with coroutines and the capture has it;
  with `VTR_ASYNC_FRAMES`, also the walk from the running frame that the throw takes.
- `src/current.cpp`: `vtr_panic_async_trace`, the running task's chain printed after a
  panic's message (with `VTR_ASYNC_FRAMES` only; the capture links it).
- `include/vtr/throw_trace/names.hpp`: `name_table`, the reader of an image's embedded
  name table, and `appended_at`, the footer of one appended to a file; its layout is
  `tools/image-builder/trace_names.py`'s.
- `src/names.cpp`: the table's checks, the binary searches over the function rows' blocks
  and the type rows, the walk through a block and the front-coded decode.
- `include/vtr/throw_trace/detail/numbers.hpp`, `src/numbers.cpp`: the reader of the
  seven-bit numbers both tables' rows are written in, one copy for both; not for
  applications.
- `include/vtr/throw_trace/causes.hpp`: `cause_of` and `cause`, an exception's cause in a
  `std::throw_with_nested` nest; `made_around`, the class a nest was made around.
- `src/causes.cpp`: `cause_of` and `made_around` (which reads the Itanium ABI's type-info
  layout), an archive member of its own (only a program that asks for a cause links it,
  and the runtime's `std::nested_exception`).
- `src/causes_microsoft.cpp`: the same two on Windows, from the Microsoft ABI's layout.
- `include/vtr/throw_trace/microsoft_abi.hpp`: where the Microsoft ABI keeps a thrown
  exception's record and what a `std::exception_ptr` points to, for that file and the
  Windows capture; not for applications.

## Ownership, cancellation, allocation
Images have one static record per exception slot per configured core. An exception that
lies in no slot (`cxxabi`) has its record in the same piece of memory, so the trace comes
and goes with it. Where the piece would have room only for the exception, it goes without
a trace, and `stats::dropped` counts it. Linux has `hosted_slots` (16) static records
shared by all threads, and Windows 32, since a held or rethrown exception is a copy there
with a record of its own. When all are taken, a throw takes a block of memory for more
from the system (`mmap`, 16 KiB; `VirtualAlloc`, 64 KiB), which the process keeps. Neither
recording nor printing takes memory from a heap, but for DbgHelp's on Windows. `print`
calls the callable with no lock held. On Linux there is no lock, and a throw, `find` and
an exception's release wait for no other thread: they work in a signal handler, whatever
its thread was doing, and in a child of `fork()`, which has none of the other threads.
(What the C++ runtime and `malloc` do in these places is theirs.) Windows' table is under
a lock, held for a few steps. On Linux the throw installs a destructor trampoline only
when it has a record; final release frees the entry before invoking the original
destructor. Null destructors and destructors that themselves throw and catch are
supported. `find` returns a copy, including when an exception_ptr crosses threads or
outlives the thread that threw it. `cause_of` and `print` take no exception from the C++
runtime (in an image, neither memory nor a slot): they ask its type information, and on
Windows the throw's own record, where the cause is. The cause it returns is the nest's own
object, valid while the outer exception lives.

### Errors
Nothing throws of its own: `find` and the allocation wrap are `noexcept`; the throw wrap
throws what it was given. A stack the unwinder cannot walk past a frame ends the trace
there (fewer frames, not an error). `find` answers `std::nullopt` for an exception never
thrown, or for whose record the throw found no memory. `print` and `print_uncaught`
are `noexcept`: what the callable throws ends the printing there and goes no further,
since a log that fails must not replace the failure it reports. That `catch (...)`, in
`print.hpp`, is the library's one conversion boundary.

## Limits and frames
- `max_frames` (16) per record; a deeper stack keeps the innermost and sets `truncated`;
  a longer chain of awaiting coroutines likewise, `awaited_truncated`.
- `slots` (4) static records per core in an image, as many as `cxxabi` has slots.
- The number of live traced exceptions is limited by memory alone. A
  throw that finds none for its record goes on without a trace; `stats::dropped` counts
  it, and `print` says so. A lookup reads the records one after the other, so it takes
  longer the more exceptions the program has held at once.
- `print` cuts `what()` at 1024 bytes, and names eight causes.
- Counters are 32-bit and wrap independently of record identity and lookup. Hosted
  counters remain per calling thread; image counters count all cores.

## Known hazards
- **An address outside the program can get a wrong name.** `name_table` takes offsets of
  32 bits from the program's start. A trace holds addresses in shared libraries too,
  further away than that: cut to 32 bits, one can fall on some function. Compare the whole
  offset first, and take the program's own start: in a shared library `__ehdr_start` is
  the library's. `print` does both; this is for a program that reads the table itself.
- Image exception references stay on their throwing core, as cxxabi requires. Storage
  is per configured core, so a selected multicore profile reserves records for every
  configured core even before it starts them.
- A coroutine's machine frames are the resume path, not who awaited it; the awaited part
  says who did. With `VTR_ASYNC_FRAMES` (0107 items 4 and 5) it is taken at the throw from
  the running task, each waiting task named by where it waits; without it (Windows, the
  32-bit boards) only once the exception leaves a coroutine's body, so one caught in the
  coroutine that threw it has none. Clang can fold two awaits of one task type in one
  function into one call, whose line is none: that task is printed without a line.
- **A child of `fork()` starts with the entries that other threads had taken.** Those
  threads are not in the child and never give them back: the child's own throws take
  others.
- A record's awaited part is written at the first boundary the exception crosses. With
  `VTR_ASYNC_FRAMES` the throw writes it first, from the running task; the boundary still
  gives the chain to one thrown while no task ran (rethrown in a task, or given to a
  waiting callback by `done.fail`).
- A group child (dns's race children: no async frame header, decision 0107 item 1) is
  not such a boundary: a throw in a task it awaits records the task and the child, but one
  made in the child's own body records no chain at the child (its resume function is in
  the machine frames) and gets the chain of the coroutine that rethrows it, the connect's
  (`dns_connect_trace_test`).
- `made_around` knows the nest types of libstdc++ (`St17_Nested_exceptionI`) and
  Microsoft's library (`_With_nested`) by their mangled names; another standard library's
  nest is named as it is.
- On Windows `cause_of` finds the nest's own object through a `std::exception_ptr`, whose
  two words point to a record of the exception and to its reference count. Microsoft's
  headers describe the record but not those words (their source is the toolset's
  `crt/src/stl/excptptr.cpp`), and a newer runtime can change them. `cause_of` compares
  the words with each other before it follows one, and the record's marks before it reads
  the rest. Where one differs, the cause is there without a name (`nested`, and a null
  `exception`). `throw_trace_causes_test` fails on such a runtime.
- On Linux, a C++ runtime that binds its own throws inside the library (built with
  `-Bsymbolic`) throws them untraced; `throw_trace_test`'s `vector::at` case fails on one.

## Not supported
- Names in a record: it holds addresses, which `print` names, or
  `tools/symbolize/symbolize.py` afterwards from the ELF, with the line. A 32-bit image
  has no table of names, so `print` gives its addresses. The table's names are short
  (template arguments as `<...>`, parameters as `()` or `(...)`), its size gated per image
  (`hello_web_trace_names_size`).
- Throws in a shared library the program loads (hosted) other than the C++ runtime: traced
  only if it calls `__cxa_throw` through its PLT, as libstdc++.so does.
- A hosted program that opts in and links libstdc++ statically (`throw-trace-linux`'s
  README).
- Naming a Windows trace offline: `tools/symbolize/symbolize.py` reads ELF files, not a
  PDB (`throw-trace-windows`'s README says how `llvm-symbolizer` does it).

## Verification
`tests/README.md` says what each test shows.
- Hosted: `throw_trace_print_test` (22 cases), `throw_trace_test` (17 cases),
  `throw_trace_awaited_test` (20 cases), `throw_trace_causes_test` (11 cases),
  `throw_trace_image_test` (8 cases), `throw_trace_names_test` (16 cases) and
  `throw_trace_lines_test` (11 cases) with a fuzz target each, and on Windows
  `throw_trace_causes_microsoft_test` (2 cases).
- In images, on five no-OS presets: `throw_print_detached_qemu`,
  `throw_print_terminate_qemu`, `throw_causes_qemu`, `throw_lifetime_qemu` and
  `coro_exceptions_qemu`.
- `throw_trace_needs_capture`: `find` without the capture does not link. A program that
  has no capture has none of its code: `web_footprint_unused`,
  `hello_minimal_footprint_no_trace`, `core_raise_footprint`.
- The examples' outputs are compared on linux-gcc, linux-clang and linux-asan;
  `consumer_traced` builds the guide's project from outside the repository.
- Through web: `web_error_test`, `hello_web_twin`, `hello_web_linux`, `hello_web_qemu`.
- Mutations: `tests/mutations.json`; the ones that survive by design say why there.

## Benchmarks
`throw_trace_bench`, 2026-12-19, Intel Core i7-4810MQ (2.80 GHz, 8 hardware threads,
not pinned), linux-clang (Ubuntu Clang 20.1.2, optimized),
`tools/bench/collect.py --runs 5 throw_trace_bench`, fastest median of five, under the
measurement lock in a lead quiet window. One-minute load: 0.66 at start, 0.71 at end.

| Benchmark | ns/op |
|---|---:|
| throw-trace: raise and catch, the trace captured | 3119.9 |
| throw-trace: find a caught failure's record | 20.4 |

A name's lookup (`name_table::function_at`, which a printed frame and the error page take
for each address), in a table of hello_web's 2,618 functions (trace_names.py's
`--fixture-bench`), 2026-12-27, the same machine and compiler, `throw_trace_bench
--filter "name a return" --cpu 2 --repeat 3`, the two table versions' programs in turn,
five rounds each under the measurement lock; one-minute load 0.97 at start and end. Each
round's figure, in ns/op:

| Table | rows | lookup |
|---|---|---:|
| version 2 | 12 bytes each, a binary search over all | 132.1 to 133.1 |
| version 3 | seven-bit numbers in blocks of 16: a search over the blocks, a walk in one | 237.1 to 238.8 |

What the capture adds: `std::stod`'s throw, caught, in a program without the capture and
with it. `research/exception-traces/capture_cost.cpp`, 2026-12-24, Ryzen 9 5950X under
WSL2, Clang 20 at `-O2`, one-minute load 4, best of 15 rounds, two runs:

| Calls between the throw and the catch | without | with |
|---|---:|---:|
| 1 | 1.7 µs | 2.9 to 3.0 µs |
| 6 | 2.4 µs | 4.0 µs |
| 21 | 4.5 µs | 6.5 µs |

A call that throws nothing took the same in both. The program grew by 2.9 KB of code
(`text`) and 4.8 KB of zeroed memory (`bss`), which is 3 KB and 5 KB in round numbers.
