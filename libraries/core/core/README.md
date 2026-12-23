# core

Status: preview (0.4.0).

The few facilities every other library needs, and nothing else. Header-only,
freestanding, no allocation, no global state.

- `VTR_ASSERT` and `vtr::panic` for broken invariants (decision 0096 item 4);
- what vtr throws for every other failure (decision 0096 items 9 to 11): the code enum
  `vtr::errc` (`io::error` is its alias), `error_domain` for a library's own codes, the
  root `vtr::failure` with its eight `final` kinds, and `vtr::raise`, the one helper
  library code throws through;
- intrusive list and queue hooks;
- big- and little-endian loads and stores on unaligned bytes;
- a printf subset for consoles without a C library;
- typed physical, bus and DMA addresses (decision 0039).

Example: `examples/core_example.cpp`.

`vtr/core/memory.hpp` exposes `memory_overlaps(pointer,bytes,pointer,bytes)` for
byte ranges on supported flat-address machines. Empty ranges do not overlap;
the comparison avoids forming overflowing end addresses and never dereferences
pointers. Callers still supply valid views for subsequent memory access.

Untrusted input: none
Footprint gate: `core_footprint`

## Files

- `include/vtr/core/panic.hpp`: `vtr::panic`, the `vtr_panic_handler` a platform
  supplies, `VTR_ASSERT` and `VTR_DEBUG_ASSERT`.
- `include/vtr/core/failure.hpp`: `errc`, `errc_name`, `to_string`, `error_domain`, the
  `library_error` concept (a library's enum with `domain_of` and `to_errc`), `failure`
  and its kinds (`io_failure`, `connection_failure`, `protocol_failure`,
  `malformed_data`, `authentication_failure`, `state_conflict`, `invalid_argument`,
  `out_of_space`), the `failure_kind` concept and `raise`.
- `include/vtr/core/intrusive.hpp`: `list_hook`, `intrusive_list`, `queue_hook`,
  `intrusive_queue`.
- `include/vtr/core/memory.hpp`: `memory_overlaps`, whether two byte ranges overlap
  (no dereference, no overflowing end address).
- `include/vtr/core/endian.hpp`: `load_be16/32`, `store_be16/32`, `load_le16/32/64`
  and `store_le16/32/64`, constexpr (no 64-bit big-endian form).
- `include/vtr/core/printf.hpp`: `vprintf_to`, the machine consoles' printf subset over
  any char sink, and `buffer_sink`; its tests are `x86_64_console_test`.
- `include/vtr/core/address.hpp`: `phys_addr`, `bus_addr`, `dma_addr` (one type per
  address space with no conversion between them), `checked_end`, and
  `address_window<From, To>`, the one way across.

## Ownership and lifetime

Intrusive containers never own their elements; an element must be unlinked before
destruction (`intrusive_list` asserts empty on destruction). Loads and stores take raw
pointers and do no bounds checks: callers check lengths first. Nothing allocates, blocks
or is cancellable; single owner, no synchronization. Hosted builds' panic prints and calls
`abort()`; on Windows it first asks `panic_hook`, if one is set, whether printing would
end (`log-windows` sets it; decision 0214); freestanding builds call `vtr_panic_handler`,
which the platform defines. Header-only: nothing is instantiated unless used.

### Errors

Nothing here throws but `raise`, whose purpose it is: `raise<Kind>(code)` throws `Kind`
with an `errc`, `raise<Kind>(e)` with a library's code (its `to_errc`, its domain and the
value as the detail). A kind is at most 32 bytes (24 on 64-bit, 12 on 32-bit), owns
nothing and copies without failing (`failure_kind`), so it fits one slot of the no-OS
exception pool and outlives any arena the throwing code used. `what()` is a static string
(the domain's description, else the code's name), never written to a peer. Which
failures throw and which stay values is decision 0096 item 4; how to use these is
`.claude/rules/errors.md`.

## Limits and frames
None: no containers with capacity, no coroutines, no allocation.

## Known hazards
- **Unchecked loads and stores.** The byte-order helpers take raw pointers and do no
  bounds checks; every caller checks lengths first (the parsers are fuzzed).
- **A Windows program can hang in a panic.** A console that is stuck (its user selects
  text, or nobody reads it) never takes the message, and the process does not end. A
  program with `log-windows`'s console output does not.
- **Intrusive elements must be unlinked before destruction.** A list asserts it is
  empty when destroyed, but an element destroyed while linked is not detected.

## Not supported

- Containers that own or allocate (by design; see `pools` and `allocators`).
- Thread-safe or lock-free hooks (single core; phase 7 adds cross-core queues).
- Big-endian hosts (the loads and stores are written for any host, but only
  little-endian ones are built and tested).

## Verification

- `tests/core_test.cpp`: list order and erase, queue FIFO order, byte order round trips;
  the address types do not convert into one another (compile-time checks), a range end
  that would reach 2^64 is refused, a window translates only ranges wholly inside it,
  including at its edges and at the top of the address space.
- `tests/core_failure_test.cpp` (`core_failure_test`): every kind's shape (compile-time), a
  raise caught by its kind, by the root and as `std::exception`, the code, domain, detail
  (all 16 bits) and `what()` with and without a domain, `is()` telling two libraries'
  equal values apart, and every code's name. Mutations: `tests/mutations.json`, each
  killed.
- `core_raise_footprint` (`tests/core_raise_probe.cpp`, an object built with each preset's
  flags): each form of `raise` is no larger than a copy of its throw, so a program pays
  nothing in `raise` for a feature it does not use (decision 0105: a throw's trace is
  captured in the runtime's `__cxa_throw`, only where a program opts in).
- Every other library's tests exercise the hooks and loads.
- The freestanding link probe links it with no hosted runtime.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py core_bench`.

| Benchmark | ns/op |
|---|---|
| load_be32 over 4 KiB | 0.4 |

Replaced 2026-12-08 by what callers pay for (pinned to CPU 2, median of 5 runs, load
about 2; `core_bench --cpu 2`):

| Benchmark | ns/op |
|---|---|
| read a TCP header's fields at offset 34 | 3.59 |
| write a TCP header's fields at offset 34 | 4.67 |
| intrusive_queue push and pop (64 queued) | 1.44 |
| intrusive_list push_back and remove (64 linked) | 4.71 |
