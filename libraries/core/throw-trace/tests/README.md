# throw-trace: what each test shows

- `throw_trace_print_test` (22 cases with `VTR_ASYNC_FRAMES`, 20 without): the text of
  `print` for a `std::exception`, for any other type, for causes (and more than eight),
  for tasks that waited, for a stack deeper than a trace, for no exception and for one
  never thrown; a text with control characters, an empty one and one too long; a callable
  that throws; the lines on standard error. And `print_uncaught` in child processes: a
  `noexcept` function, a thread, a detached task, a handler set before, an end without an
  exception, an exception already handled, and a program that does not ask. With
  `VTR_ASYNC_FRAMES`: a `vtr::panic` in a task prints the tasks after its message, each
  waiting one at the line of its await, and so does a `std::terminate` without an
  exception. linux-gcc, linux-clang, linux-asan, windows-clang.
- `throw_trace_lines_test` (11 cases) on the table `trace_names.py --fixture-lines`
  writes: each call's file, line and inlined functions; its name and place in each of the
  application's inlined there and its place in the function that holds it; its source
  line's text; an address that is no call's; a cut name; bytes that are no table, and
  every byte of one damaged in turn. `throw_trace_lines_fuzz` with its seeds.
- `throw_print_detached_qemu`, `throw_print_terminate_qemu`
  (`tests/freestanding/throw_print.cpp`): `print` on a board's console, the second also
  with no memory left and every exception slot taken, and what `print_uncaught` adds
  before the panic. The UEFI presets name functions, files and lines, the kernel image
  functions alone; the others print addresses. With `VTR_ASYNC_FRAMES` (the 64-bit images)
  an exception caught in the task it is thrown in names the tasks that wait for it, and on
  UEFI the line the awaiting one waits at.
- `throw_trace_test` (17 cases): a raise through two named functions, an application's own
  throw, `std::vector::at`'s throw from the standard library, a catch of a base at another
  address, truncation at 16, `throw;` and a copied `exception_ptr` rethrown (the original
  throw's trace), a caught exception replaced by another (the replacement's), a newer
  throw caught inside a catch, `make_exception_ptr` (none, at a reused address), a
  retained record, four exceptions across eight later throws, a thousand held at once each
  with its trace, the trace of what an `exception_ptr` holds, null destructors, a
  reentrant original destructor, the counter. linux-gcc, linux-clang (optimized),
  linux-asan, windows-clang; on Linux the standard library's throw is libstdc++.so's own,
  reached by interposition.
- `throw_trace_awaited_test` (19 cases with `VTR_ASYNC_FRAMES`, 7 without): the chain from
  three awaits deep, innermost first, ending at the detached starter, or at the top task
  when it is resumed by its handle; a `when_all` child's through the runner to the
  awaiting task; a `task_scope` child's up to its starter, kept through join's rethrow,
  without the joining task; exactly sixteen kept whole, a longer chain cut and said so.
  Without the option a throw caught where it was thrown has none; with it, that task and
  its starter, each waiting task given by where it waits, and: a task resumed inside
  another's run records its own chain and the other's after it ends, also when it then
  starts one that parks, which gives the core back to the other; a task that awaited
  one which parked is current again, and none is once all have stopped; a chain elided
  into one frame (one allocation on an optimizing Clang) records each task at its await;
  a throw outside every task, in a record's place that had tasks, has none and takes the
  chain of the task it is first rethrown in, as one given to a waiting callback
  (`done.fail`) takes the waiting task's: the boundary's attach still gives these their
  chain with the option; an exception caught in one task and rethrown in another keeps
  the first's; a foreign awaiter's throw, from its resume (resumed from outside every
  task) or its suspend (caught at the boundary or in the awaiting task, also when resumed
  inside another's run), records the awaiting task; a task parked by a foreign awaiter
  whose suspend may throw is current no longer.
  linux-gcc, linux-clang and windows-clang (each frame read as the walk reads it, elided
  or not).
- `throw_trace_image_test` (8 cases): actual image capture and slot accessor sources over
  two portable runtime states, with a stand-in platform index and final throw handoff.
  Identical slot indices on distinct cores keep independent records; a record keeps the
  first chain of awaiting tasks it is given, and that it was cut; dependents name their
  primary; foreign-core access and an invalid platform index panic. Exceptions in memory
  have their trace in the same piece, whichever of them is thrown or ends first, and go
  without one, counted, when there is room for the exception alone. linux-gcc,
  linux-clang, linux-asan.
- `throw_trace_causes_test` (11 cases): two wraps give three exceptions, each with its own
  trace (the cause's deeper); a cause found twice is one object, whole after the call,
  also where the `std::exception` is not at its start or is a virtual base, or a copy of
  the cause would throw; none outside a nest or in a nest made outside a handler; a cause
  of another type is there, unnamed; each level named by the class it was made around, an
  application's own `nested_exception` class by itself; a failure kind (final) thrown with
  `throw_with_nested` drops its cause. linux-gcc, linux-clang and windows-clang.
  `windows_error_page_test` (`tests/windows/`) renders web's error page there.
- `throw_trace_causes_microsoft_test` (2 cases, windows-clang): with one word of a real
  nest's `exception_ptr` or record changed, the cause is there without a name.
- `throw_trace_windows_test` (throw-trace-windows): how records follow Windows' copies.
- `throw_causes_qemu` (`tests/freestanding/throw_causes.cpp`) wraps twice in an image and
  prints three traces, each level named by its class, three exceptions living while the
  nest is caught and none after: kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel,
  qemu-riscv32 and qemu-cortex-m.
- `coro_exceptions_qemu` (coro's image, with the capture) prints a caught exception's
  awaited part, eleven frames from nine awaits deep to the detached starter, each named
  from the ELF by `tools/symbolize/symbolize.py`, on the same five profiles.
- `throw_lifetime_qemu` (`tests/freestanding/throw_lifetime.cpp`) holds forty exceptions
  across eight more throws and throws each again: its own object, with the trace of its
  first throw. The same for one of a thousand bytes, and with no memory left, when the
  traces are in the slots' static records. One never thrown has none. On all five.
- `throw_trace_names_test` (16 cases) on the table `trace_names.py --fixture` writes:
  every function by any offset inside it, gaps and ends, a 255-byte name and a short
  buffer, types by exact offset, refused headers (a function part past the table, more
  blocks than it has words for), a cut name, a restart past the end, a block of function
  rows that starts past its part or runs past it, two functions at one start (a row that
  starts before the end of the one before), `open_at`, the application's functions in a
  classed table and none in an unclassed one, an appended table's footer placed and
  refused (`appended_at`); and on the bench's table (`--fixture-bench`), each of 2,618
  functions of random sizes and gaps at its first and last byte, the gaps after them
  empty. `throw_trace_names_fuzz` with its seeds (a table, and one appended to a file,
  `--fixture` and `--fixture-appended`). The
  writer's own tests are `tools/tests/test_trace_names.py`; in an image,
  `hello_web_qemu` (names on the page); appended to a Linux program, throw-trace-linux's
  `throw_trace_linux_appended_test`, `hello_web_twin` and `hello_web_linux`.

## What keeps a test honest

- The retained-trace test first checks that each captured record names the caught object.
  Compared only with snapshots from the same lookup, a lookup that always answered another
  live exception's record would pass.
- The null-destructor case frees a table full of `int` exceptions and then holds larger
  ones: with other sizes, a reused address cannot hide a record that was not given back.
  The reentrant destructor's case needs its entry released before the original destructor
  runs, since its new throw cannot reuse the object's address.
- One mutant is an expected survivor: that an image's record changes while an interrupted
  reader of the same core copies it is defended against and not modelled.

## Hosted timing

2026-12-19, under the measurement lock, `tools/bench/collect.py --runs 5
throw_trace_bench`; Intel i7-4810MQ 2.80 GHz, 8 hardware threads, unpinned; Ubuntu Clang
20.1.2 optimized; load 0.66 to 0.71; the fastest median of five. Raise and catch with the
capture: 3119.9 ns. Finding a caught failure's record: 20.4 ns.
