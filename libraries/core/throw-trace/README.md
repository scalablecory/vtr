# throw-trace

Status: experimental (0.1.0). Decision 0105.

Names: target `vtr::throw-trace`, include `<vtr/throw_trace/...>`, namespace `vtr::throw_trace`.

The stack trace of a failure thrown through `vtr::raise`, captured at the raise and found
again by the catch. It defines the weak observer core's `raise` calls, so only a program
that asks for traces (by calling `find`) captures any; it holds return addresses, and
naming them is the host's (web's error page, decision 0105). It is not a general
exception tracer: a `throw` that bypasses `raise` has no trace.

- A trace per raise, taken with the Itanium ABI's `_Unwind_Backtrace` (libgcc hosted,
  `libraries/core/unwind` in an image), `raise`'s own frame first.
- A fixed ring of records: no heap, no lock; a record being overwritten is skipped.
- `find` matches the caught failure's kind, code, domain and detail, the newest first.
- Pay-for-use, but for the hook: without `find` the program links none of it; `raise`
  still tests one null address, 30 to 40 bytes per instantiation (decision 0105).

API: `vtr/throw_trace/trace.hpp` (`record`, `find`, `counters`).

```cpp
try {
  mount();
} catch (const vtr::failure& e) {
  if (const auto trace = vtr::throw_trace::find(e))
    for (std::uint8_t i = 0; i < trace->count; ++i)
      log(trace->frames[i]); // return addresses, the raise first
}
```

Example: `examples/throw_trace_example.cpp` (a raise two calls deep and its addresses).

Untrusted input: none (it reads its own stack through the unwinder).
Footprint gate: `throw-trace_footprint`.

## Files
- `include/vtr/throw_trace/trace.hpp`: the record, its limits, `find` and the counters.
- `src/capture.cpp`: `vtr_failure_raised`, the ring and `find`.

## Ownership, cancellation, allocation
The ring is static (four records of sixteen addresses, about 600 bytes on a 64-bit
target), written by the raising core and read by a catch. Nothing allocates. `find`
returns a copy.

### Errors
Nothing throws: `vtr_failure_raised` and `find` are `noexcept`. A stack the unwinder cannot
walk past a frame ends the trace there (fewer frames, not an error). `find` answers
`std::nullopt` for an exception that is not a `vtr::failure`, was not raised, or whose
record is gone.

## Limits and frames
- `max_frames` (16) per record; a deeper stack keeps the innermost and sets `truncated`.
- `slots` (4) records: the exception pool's four per core (decision 0096 item 9). A fifth
  raise before a catch overwrites the oldest.
- The counters are 32-bit and wrap; at the wrap `find` looks at fewer records once.

## Known hazards
- Two raises of the same kind, code, domain and detail before one catch: `find` answers the
  newer, the one that escaped when the first was caught inside.
- Several cores raising at once share the ring: a record another core overwrites while
  `find` copies it is skipped (counted as torn), so a catch may find none.
- A coroutine's trace is the machine stack: resumed by an executor, it shows the resume
  path, not who awaited it.

## Not supported
- An exception thrown without `vtr::raise` (an application's own `throw`, `bad_alloc`):
  no record; `find` answers `std::nullopt` (`throw_trace_test`).
- Names: the record holds addresses only.

## Verification
- `throw_trace_test` (8 cases): the frames of a raise through two named functions, a
  library's domain and detail, truncation at 16, the newest of two raises of one kind, a
  newer raise of the same kind with another code or detail skipped, a record overwritten
  by four raises, a plain throw unrecorded, the counter. linux-gcc,
  linux-clang (optimized), linux-asan.
- The example runs, and the footprint gate holds it to throw-trace's closure.
- Through web: `web_error_test`, `hello_web_twin`, `hello_web_linux`, `hello_web_qemu`.
- Mutations: `tests/mutations.json`; three survive by design (the walk's one-lap bound,
  the null check of a non-failure, the torn-record check that needs a second core).

## Benchmarks
`throw_trace_bench` (linux-gcc, i7-4810MQ, 2026-12-14, load average 9.7 from other
builds, lock not held: indicative only): a raise caught at once with the capture linked,
4.1 us; `find` of a caught failure's record, 51 ns. The capture runs only on a raise,
never on a hot path; the raise without it is not yet measured beside it.
