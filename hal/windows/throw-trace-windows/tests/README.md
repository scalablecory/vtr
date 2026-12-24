# throw-trace-windows: tests

`throw_trace_windows_test` (14 cases), windows-clang:

- a caught exception's record ends with its handler, also where an SEH handler takes it;
- `throw;` keeps the one record and counts no throw;
- held copies keep theirs until the last holder lets go: destroyed, assigned another
  exception, assigned to itself, or assigned an exception that the old one owns;
- exceptions that end unseen by the runtime do not fill the table: a thousand at one address,
  and at twice as many stack depths as there are records. The test leaves from an SEH filter
  with `RtlRestoreContext`, so that nothing unwinds;
- a never-thrown exception (`std::make_exception_ptr`) at an address where one of those left
  its record has no trace;
- a thread that ends in its handler (`ExitThread`) gives up its record;
- a throw on one fiber leaves another fiber's record;
- a copy constructor that throws, catches and rethrows meanwhile takes no trace from the
  exception being copied;
- two threads that let go of one exception at once free its record, 500 times;
- eight threads each find all 2,000 of their own throws, held and rethrown, with none dropped;
- another use of `RaiseException` is passed on with its arguments;
- a throw from a handler, and from a handler in that handler, has the frames of a throw from
  outside one, but for the function's own.

The footprint gate reads the function names in the PDBs of the two benchmarks, which are one
source: `throw_trace_windows_unselected` finds no replacement in the one linked without the
capture, and `throw_trace_windows_selected` finds them in the other, so the search works.
Their names lack "footprint" because the top-level project turns such tests off on Windows.

Builds of `libraries/core/throw-trace/tests/throw_trace_needs_capture.cpp`:

| Test | What is wrong | Refused by |
|---|---|---|
| `throw_trace_windows_links` | nothing | |
| `throw_trace_windows_needs_capture` | no capture | the linker (`find`) |
| `throw_trace_windows_needs_wraps` | no `/wrap` options | the linker (`__real_` names) |
| `throw_trace_windows_needs_every_name` | one name less | the linker (that name) |
| `throw_trace_windows_refuses_dll_program` | the program uses the runtime's DLL | the linker (`RuntimeLibrary`) |
| `throw_trace_windows_refuses_dll_build` | the capture is compiled for the DLL | the compiler |
| `throw_trace_windows_refuses_dll_setting` | the build is set to the DLL | CMake |
| `throw_trace_windows_refuses_link_exe` | the build is set to Microsoft's linker | CMake |
