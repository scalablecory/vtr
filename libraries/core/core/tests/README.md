# core tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/core/tests/mutations.json`).

## Tests

- `core_test.cpp`: list order and erase, queue order, `take`, and removal from the middle,
  the tail and the head; that pushing a queued element panics; byte order round trips;
  each load and store at a place, at the last one inside and the first outside, and the
  bytes that a store writes; the address types do not convert into one another
  (compile-time checks), a range end that would reach 2^64 is refused, a window translates
  only ranges wholly inside it, including at its edges and at the top of the address
  space; `memory_overlaps` for empty, adjacent and top-address ranges; what a panic prints,
  to the byte, for an assertion, a call, one in a template, in an inline function and in a
  default argument; that the program holds no function's name for an assertion (Linux); on
  Windows, a panic with and without its hook. `core_panic_refused.cpp` is compiled only: a
  panic in constant evaluation is refused.
- `core_failure_test.cpp`: every kind's shape (compile-time), a raise caught by its kind,
  by the root and as `std::exception`, the code, domain, detail (all 16 bits) and `what()`
  with and without a domain, `is()` telling two libraries' equal values apart, every
  code's name, each kind's usual code, and listed codes: their text, their errc with and
  without a `to_errc`, and one that was forgotten. `core_failure_refused.cpp` is compiled
  only: a list of another length than it says, one without a code that the enum has, an
  enum of more than 16 bits, and a kind without a usual code raised without one.
- `core_failure_note_test.cpp`: each kind with a library's code and one with a plain code,
  a `std::bad_alloc`, which ends the program, a `std::logic_error` whose words just fit
  and one with a character more, and an `int`.
- `core_intrusive_test.cpp`: `insert` before the first, in the middle and before one that
  is in no list, `back`; copies and assignments of linked and queued elements, a queue
  that moves and one destroyed with an element in it, `auto_unlink_hook` at each end and
  in the middle, and loops over a list that take the current element out or destroy it, or
  take out the next one, which panics.
- `core_bytes_test.cpp`: `from_be`, `from_le`, `to_be` and `to_le` against bytes written
  out, against `endian.hpp`, for each bit of each size, with signs, and of a part of an
  array. `core_bytes_refused.cpp` is compiled only: a wrong length, a bool and a length
  that only the running program knows are each refused with their text.
- `core_output_test.cpp`: `end_of_output` in a child process whose stdout takes
  everything, is not open for writing, is a pipe that nobody reads, or is `/dev/full`
  (Linux): the status in each case, given and by default, the message with the system's
  reason, and the other one when only the stream's error flag is left (no buffer, or a
  flush that failed in the middle and a stdout that works again after it); a program that
  printed nothing; `std::cout`. `core_output_refused.cpp` is compiled only: it compiles as
  a hosted program, and with `-ffreestanding` there is no `end_of_output`.
- `core_out_of_memory_test.cpp`: the panic's text for a source and a size, for no bytes,
  for the largest number, for a name that is cut, and for a source without a size;
  `end_on_bad_alloc` with and without the exception's address, for a `bad_alloc`, a
  `bad_array_new_length`, another exception, a number and none.
- `core_raise_footprint` (`core_raise_probe.cpp`, an object built with each preset's
  flags): each form of `raise` is no larger than a copy of its throw, so a program pays
  nothing in `raise` for a feature it does not use (decision 0105: a throw's trace is
  captured in the runtime's `__cxa_throw`, only where a program opts in).
- `x86_64_console_test` (`hal/x86_64`): the printf subset.
- The examples run as tests, and each one's output is compared with its `.out` file.

## Measurements

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6
(`tools/bench/collect.py core_bench`): `load_be32` over 4 KiB, 0.4 ns each. The README's
rows replaced it with what callers pay for.
