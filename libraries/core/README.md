# core

The libraries everything else stands on: memory, buffers, coroutines, time and numbers.
All are portable and freestanding. Several put their names in plain `vtr` rather than a
namespace of their own (see the "Names that differ" table in
[libraries/README.md](../README.md#names-that-differ)). Each library's README cites the
decision records behind it.

| Library | What it is for |
|---|---|
| [`core`](core/README.md) | What every library needs and nothing more: `panic`, byte order, typed physical, bus and DMA addresses, intrusive links, a small `printf`-style formatter for consoles |
| [`buffer`](buffer/README.md) | `vtr::lease` (one owned buffer with headroom and tailroom), slices shared from it, bounded chains |
| [`pools`](pools/README.md) | `buffer_pool` and `object_pool`: fixed-size pools over caller memory that hand out leases and handles |
| [`allocators`](allocators/README.md) | The allocator family: pages, arenas, size-class pools, providers, the `std` adapter |
| [`arena`](arena/README.md) | The one per-request arena: an inline bump, pages from a buffer pool, larger runs from the heap |
| [`gheap`](gheap/README.md) | The general heap: blocks of any size and lifetime, freed from any thread, without their size too |
| [`coro`](coro/README.md) | `vtr::task<T>` and where its frames come from; `when_all`; no scheduler |
| [`sync`](sync/README.md) | One core's `event`, `semaphore`, `mutex` and `channel`; across cores, the rings and `wake_flag` |
| [`time`](time/README.md) | Clocks, durations, deadlines and the intrusive timer heap; not the `libraries/time/` area |
| [`random`](random/README.md) | Entropy sources, SipHash keys and a fast generator for protocol randomness |
| [`telemetry`](telemetry/README.md) | Counters and gauges, and their text dump |
| [`log`](log/README.md) | The event log: typed records in per-core rings, sinks (console, recording) written by a drain task, compile-time filtering |
| [`wide`](wide/README.md) | Fixed-width multi-precision integers (`UInt<Bits>`, `Int<Bits>`) |
| [`wide-text`](wide-text/README.md) | Those numbers as decimal text, and a number from a text or a reason why it is none |
| [`fmath`](fmath/README.md) | Freestanding double-precision math with stated accuracy |
| [`linalg`](linalg/README.md) | Fixed-size dense linear algebra in double precision |
| [`charconv`](charconv/README.md) | Numbers to and from decimal text, exactly: integers of every width, doubles and floats correctly rounded and shortest; a number's text in one call |
| [`parse`](parse/README.md) | One parser for a whole text, for pieces and for a stream: a `step` for each decision, or a kernel over an iterator; tests at every cut |
| [`members`](members/README.md) | The members of a program's own struct, found by the compiler: how many, their names, types and places |
| [`unwind`](unwind/README.md) | The DWARF unwinder no-OS images throw through: `.eh_frame` rows, the search table, two-phase raise |
| [`throw-trace`](throw-trace/README.md) | The stack trace of a failure raised with `vtr::raise`, captured at the raise and found by the catch |
| [`cxxabi`](cxxabi/README.md) | The C++ runtime no-OS images throw and catch with: personality routine, LSDA, `__cxa_*`, exceptions in slots and then in memory |
| [`c-functions`](c-functions/README.md) | `memcpy` and the six others that compiled code calls, and `std::terminate`, for a program without a C library |

## How they depend on each other

`a <- b` means b depends on a:

```text
core       <- buffer, pools, allocators, coro, time, random, telemetry, wide, charconv,
              parse, c-functions
buffer     <- pools
allocators <- coro, gheap
allocators, buffer, pools <- arena
wide       <- fmath <- linalg
wide, charconv <- wide-text
```

`sync` depends on `executor` (`libraries/io/`), not on anything here: an area is a topic,
not a layer.

## Shared conventions

- **Leases, not copies.** Storage handed between libraries is a `vtr::lease`; its owner
  (a pool, an allocator) gets it back when the lease is destroyed. `empty()` on a lease
  means "no storage", not "size 0".
- **Bounded, and failure is a value.** A pool or allocator that is exhausted returns an
  empty lease, a null pointer or an error, counted in its statistics; it never blocks
  and never falls back to a general-purpose heap.
- **Single core unless named.** Nothing here synchronizes except `sync`'s rings, and
  `gheap` and the `allocators` built for several cores (`VTR_ALLOC_MAX_CPUS`).
- **Floating point as written.** `fmath` and `linalg` results are tested against a
  higher-precision reference and must not change with FMA (the `linux-fma` preset).
