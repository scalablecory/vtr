# throw-trace-windows

Status: experimental (0.1.0). Decisions 0230 and 0257.

Names: target `vtr::throw-trace-windows`, include `<vtr/throw_trace/windows.hpp>`, namespace
`vtr::throw_trace::windows_runtime`: throw-trace's capture on Windows.

throw-trace (`libraries/core/throw-trace`) records the stack of every throw in a program
that opts in (`vtr::throw-trace-capture`). On Windows a throw is Microsoft's runtime calling
the system, and the exception is copied each time it is held or rethrown. So this component
replaces the runtime's functions that throw, hold, rethrow and end an exception, when the
program is linked (lld-link's `/wrap`), and a record follows the copies. Nothing else uses
it: an application opts in through `vtr::throw-trace-capture`, never by linking this alone.

- Every throw of the program is traced, and those of the C++ library in it (`vector::at`'s
  `out_of_range`).
- `throw;`, `std::rethrow_exception` and a held `std::exception_ptr` show the first throw.
  `std::make_exception_ptr` shows none.
- Any thread may throw, hold, rethrow, let go and look up.
- An exception that ends unseen by the runtime does not keep its record: its thread ended in
  the handler, or a DLL's handler took it.
- A trace has the handler that threw and then its function's caller, as on Linux, without
  the runtime's frames between them.

API: `vtr/throw_trace/windows.hpp` (`windows_runtime::records_in_use`). Lookup is
throw-trace's `find`. [USAGE.md](USAGE.md) shows it in use.

```cmake
vtr_throw_trace(my_server)  # every throw traced, and a .pdb file with the names
```

A record holds addresses. `throw_trace::print` names them inside the program through
DbgHelp, from its PDB (`examples/throw_trace_windows_first.cpp`). To name them later,
subtract where the program was loaded, add the image base in its file, and give them to
`llvm-symbolizer --obj=PROGRAM.exe` (`examples/throw_trace_windows_example.cpp`). A return
address is the instruction after the call: subtract one for the call's line.

Untrusted input: none.
Footprint gate: `throw_trace_windows_unselected`

## Files
- `include/vtr/throw_trace/windows.hpp`: which functions are replaced and what each does,
  and `records_in_use`.
- `src/capture.cpp`: the replacements, the table, `find`, `counters` and the awaited part's
  writer.
- `src/places.cpp`: what `print` asks of Windows: the name, file and line of an address
  through DbgHelp, and standard error.
- `linker.cmake`: refuses another linker than LLD and the runtime as a DLL.

## Ownership, cancellation, allocation
A table of records that all threads share, under one lock, and a few words per thread. The
first `hosted_slots` (32) records are static. When all are taken, the table grows by 64
KiB from `VirtualAlloc`, which it keeps; without that memory a throw is untraced and
counted (`counters().dropped`). The stack is walked before the lock is taken; under it
runs no code of the program's or the runtime's, and of the system's only that call.
`print` holds a lock of its own around DbgHelp, which allocates.

An exception that is caught takes one record, one that a `std::exception_ptr` holds another,
and its rethrow a third while that is handled. `web_error_test` needs 7 at its peak, for one
page about nested exceptions on one thread.

### Errors
`records_in_use` is `noexcept`. The replaced functions throw what the runtime's do. A throw
out of a `noexcept` function ends the program as it does without the capture.

## Limits and frames
Records of `max_frames` (16) frames, throw-trace's. No coroutines.

## Known hazards
- **DbgHelp serves one thread at a time**: a program that calls it itself must not do so
  while another thread prints a trace.
- **A new toolset**: it can change what the seven functions do, or how a
  `std::exception_ptr` is laid out, which no header states (its source is the installed
  `crt/src/stl/excptptr.cpp`). A name that is gone stops the link. A changed layout is
  noticed at run time, and held exceptions are then untraced. `throw_trace_windows_test`
  fails in either case. Checked with toolset 14.37.32822.
- **Counting references**: the replacements count a `std::exception_ptr`'s references down themselves while others
  hold it, so that two threads cannot both miss that they are the last.
- **LLD's `/wrap`**: LLD 20 needs two `/INCLUDE` options for this use of `/wrap`; they are in
  `src/capture.cpp`, with the reasons.

## Not supported
- The C++ runtime as a DLL (`/MD`): refused when configured, compiled and linked.
- Microsoft's link.exe, which has no `/wrap`: refused when configured.
- Throws inside a DLL that has a runtime of its own: untraced. When the program catches one,
  `find` answers none.
- 32-bit and ARM64 Windows: the record's offsets are the 64-bit ones, and only x86-64 is
  built and tested.

## Verification
All on windows-clang; case by case in `tests/README.md`.
- `throw_trace_windows_test` (14 cases): a record follows the copies of its exception and
  ends with each, whichever way that ends and on whichever thread.
- Eight builds of one program: whole, it links; without the capture, the linker's options or
  one of the runtime's names, or with the runtime as a DLL, it is refused at link, compile or
  configure time, as is another linker.
- throw-trace's `throw_trace_test`, `throw_trace_awaited_test` and `throw_trace_causes_test`
  run with this capture, as do `web_error_test`, `dns_connect_trace_test` and
  `windows_error_page_test`.
- `throw_trace_windows_unselected`: a program that throws and is linked without the capture
  has none of its functions, by the names in its PDB. `throw_trace_windows_selected` finds
  them in the same program linked with it.
- Mutations: `tests/mutations.json`; those that survive by design say why there.

## Benchmarks
`throw_trace_windows_bench` and `throw_untraced_windows_bench` are one source, linked with the
capture and without. 2026-12-23, AMD Ryzen 9 5950X (32 hardware threads, not pinned),
Windows 11 build 26300, windows-clang (Clang 20.1.2, optimized), the two in turn, five
rounds of each program's median of five. Not a quiet window: a build began in the first
round, and WSL's 1-minute load rose from 2.0 to 4.7.

| ns/op, median of 5 rounds (range) | Traced | Untraced |
|---|---:|---:|
| raise and catch | 2,536 (2,535 to 2,601) | 1,700 (1,678 to 1,704) |
| raise, hold, rethrow and catch | 5,195 (5,091 to 5,223) | 3,770 (3,742 to 3,818) |
| an empty exception_ptr made and destroyed | 2.51 (2.43 to 2.52) | 3.19 (3.19 to 3.21) |

A traced throw costs about 0.8 us more, for a stack a few frames deep. The last row is what
every use of an empty pointer pays, a finished coroutine's included. It is lower with the
capture because the replacement tests for an empty pointer first and returns; the runtime's
own function goes through a shared one that saves registers and tests twice. It is no gain to
count on.
