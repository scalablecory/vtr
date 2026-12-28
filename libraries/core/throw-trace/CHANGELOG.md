# Changelog: throw-trace

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- In an image, `print_uncaught` calls the platform's `vtr_program_ends` before the first
  word, where the platform has one: a Pico 2 lets its pins go first, since the text takes
  milliseconds. Tested by `pico2_start_traced_qemu` of `platforms/rp2350-pico2`.

- The name table's version 3: a function's row is three numbers of seven bits a byte (its
  start as the difference from the end of the one before, its size, its name) in blocks
  of 16, where version 2 took 12 bytes. `name_table` searches the blocks' first starts and
  walks one block; the line table's number reader is shared (`detail/numbers.hpp`). A
  table of version 2 is refused: trace_names.py writes every image's and program's at
  build time.
  Usage guide unchanged: no call or output a guide shows changed.

- With `VTR_ASYNC_FRAMES`, a throw from a foreign awaiter's `await_suspend` records the
  awaiting task's chain (coro's wrapper keeps the task current while a suspend that may
  throw runs); before, it walked from the task that ran before it, or none. The boundary's
  attach stays with the option: it gives the chain to an exception thrown while no task
  ran. Usage guide unchanged: no call or output a guide shows changed.

- With `VTR_ASYNC_FRAMES` (coro's full tier, decision 0107 items 4 and 5): a throw takes
  the chain of tasks from the running one, so one caught where it was thrown has it too;
  each waiting task is printed with the line where it waits; a `vtr::panic` and a
  `std::terminate` without an exception print the running task's chain (`src/current.cpp`,
  `vtr_panic_async_trace`, which the capture links). Usage guide: the tasks' lines and the
  panic's, in the awaited example's output, which differs between GCC and Clang
  (`throw_trace_awaited.clang.out`).
- `print` (`vtr/throw_trace/print.hpp`, decision 0257) writes an exception with its trace,
  its causes and the tasks that waited, each function with file and line and those that
  the compiler inlined: to standard error, a board's console, or a callable that takes a
  line. The same call on Linux, on Windows and in an image.
- `print_uncaught` prints the exception that ends the program: one that nobody catches,
  one that leaves a `noexcept` function, and one that leaves a detached task.
- `vtr_throw_trace(TARGET)` in CMake links the capture and gives the program its names and
  lines. `vtr_trace_names` says when it configures which tool is missing, and that `-s`
  leaves nothing to write.
- `find` takes a `std::exception_ptr`, so also an exception that is no `std::exception`.
- On Linux and Windows a throw has a trace however many exceptions are held: the table
  grows with memory from the system. `stats::dropped` counts a throw that finds no memory.
- In an image an exception that lies in memory (cxxabi's change of decision 0257 item 18)
  has its trace in the same piece. The traces of any number of held exceptions stay, and
  `stats::dropped` counts a piece that had room for the exception alone.
- `cause_of` no longer rethrows on Linux and in an image, so it takes no exception slot.
- `line_table` (`vtr/throw_trace/lines.hpp`) reads the table of source lines. Its
  `place_at` gives a call's file and line as text, `source_at` the text of that line,
  where the table has it, and `inlined_at` the names of the application's functions
  inlined there: web's error page shows them. The table's format is new (`VTL4`).

Usage guide unchanged: `place_at`, `source_at` and `inlined_at` are for a page that names
frames its own way; `print`, which the guide shows, prints what it did.

- Fix: a throw in a child of `fork()`, or a `find` in a signal handler, could wait for
  ever on Linux: the table's lock was held by a thread that the child does not have, or
  that the signal had interrupted. The table has no lock now. 32 threads that only throw
  are six times as fast; one thread's throw costs the same. New hazard, in the README:
  "A child of `fork()` starts with the entries that other threads had taken."
- A usage guide (`USAGE.md`) and three examples whose output is tested, on Linux. The
  per-test list moved from the README to `tests/README.md`.
- Known hazard, now in the README; the code is as it was:
  "An address outside the program can get a wrong name."
- Fix (`trace_names.py`): a function that begins with an inlined call is classed by its
  own file, so an application's `main` is the application's; and a coroutine without
  parameters is `bill()` in GCC's builds too, not `bill(...)`.
- On Windows every throw is traced as elsewhere, with `vtr::throw-trace-capture`, which links
  `throw-trace-windows` there (decision 0230). `hosted_slots` is 32 on Windows. `captures`
  is true everywhere.
- On Windows `cause_of` and `made_around` work. Hazard: `cause_of` there depends on what a
  `std::exception_ptr` of Microsoft's library points to. Where a newer runtime changed
  that, a cause is reported without its exception.

- The awaited part is shown under a `task_scope` (a child's chain ends at its starter and
  survives join's rethrow) and in an image (`coro_exceptions_qemu` prints it on the five
  no-OS profiles, named offline by `tools/symbolize/symbolize.py`, which now looks an
  `(awaited)` frame up at its own address).

- Trace storage follows live exceptions: images index primary slots per core; Linux
  shares a bounded synchronized table across threads and releases entries through a
  destructor trampoline preserving the original destructor. Exhaustion counts dropped
  traces instead of overwriting live records. Never-thrown objects remain untraced.

- `cause_of` (`vtr/throw_trace/causes.hpp`, decision 0107 item 8): an exception's cause in
  a `std::throw_with_nested` nest, each found with its own record; `made_around`, the
  class a nest was made around.

- `name_table::appended_at` (decision 0107 item 10a): where a table appended to a hosted
  program's file starts, from its 8-byte footer (the size, `VTRN`); fuzzed with the
  table (`throw_trace_names_fuzz`, a new seed).

- The name table's version 2 (decision 0107 item 10a): a header flag says the table
  classes its functions, a row's name bit marks the application's (`name_table::classed`,
  `application_at`); the block size is one byte. Version 1 tables are refused.

- A record's awaited part (decision 0107 items 1 to 3): the capture wraps coro's
  `vtr_coro_keep_exception`, and the first coroutine boundary an exception crosses writes
  the coroutines awaiting it (`record::awaited`, `awaiters`, `awaited_truncated`). The
  library depends on `coro`.
- New, experimental (decision 0105): the stack trace of every thrown exception, captured
  by the link-time wrap of the runtime's `__cxa_throw` (`vtr::throw-trace-capture`, only in
  a program that opts in) into a ring of four records of sixteen return addresses, and
  found by the catch with `find`, by the thrown object's address. Rethrows show the
  original throw. (First captured at `vtr::raise` through a weak observer in core, which
  cost every program; replaced before release.)
- `name_table` (`vtr/throw_trace/names.hpp`, decision 0107 item 10): the reader of an
  image's embedded front-coded name table, which `tools/image-builder/trace_names.py`
  writes; fuzzed (`throw_trace_names_fuzz`).
- Hosted, the ring and its counters are per thread (`thread_local`, constant-initialized):
  every thread's throw reached one four-slot ring written without a lock.
