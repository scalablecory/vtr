# core-cache

Status: experimental (0.1.0). Decision 0029 (heap topology).

Names: target `vtr::core-cache`, include `<vtr/core-cache/...>`, namespace
`vtr::core_cache`.

Per-core allocation caches with batched remote return. One region (from a NUMA node's
memory provider) is split into equal per-core spans. A core allocates from its own span
with no atomics or locks; a block freed on another core travels back to its owner in
batches. It is a separate library from `allocators` so single-core users do not depend
on `sync`. [USAGE.md](USAGE.md) shows it in use.

- Size classes of 16 B to 4 KiB (powers of two), 16-byte aligned.
- Remote frees batched per owner and sent through the owner's `sync::mpsc_ring`.
- `flush` and `collect`, called at the loop's idle point, send and reclaim them.
- Counters per core: allocations, local and remote frees, batches, refusals, bytes lent.

API: `vtr/core-cache/core_cache.hpp` (`core_heaps<Cores, Batch, Ring>`, its `on(i)`
returning core i's `cache`, a cache's `stats()`).

When to choose it over `allocators::default_pool` (decision 0040, Consequences): the
default pool is the default (coroutine frames included). It is unbounded, needs no
flush, and finds the CPU from the platform hook. Use `core-cache` when each core's
memory must be bounded, or must come from a given region such as a NUMA node's memory.
The price is bounded rings and calling `flush`/`collect` at the idle point.

Examples: `examples/core_cache_example.cpp` (two threads, a million packets handed over),
`examples/core_cache_left.cpp` (every block brought home, and the one that is missing).

Untrusted input: none.
Footprint gate: `core-cache_footprint`.

## Ownership, cancellation, allocation
Each `cache` belongs to its core: only that core calls it. Blocks may be freed on any
core. Nothing is allocated beyond the region; the rings and batches are inline.

## Limits and frames
- Size classes 16 to 4096 bytes; larger or over-aligned requests fail (`refused`).
- A core's span is `region / Cores` bytes, carved in class-sized steps and never given
  to another core: a core that frees much memory to one class cannot reuse it for another.
- A batch is sent at `Batch` blocks per destination (default 32), linked through the
  blocks' payloads; `Ring` batches per owner's return ring (default 16); a 16-byte
  header per block. A block freed twice panics, by its own core or by another.
- No coroutines, no frames.

## Known hazards
- **Teardown order**: stop every producer of frees, then go in rounds: every core's
  `flush()`, and after them all every core's `collect()`, until a round has every flush
  return true and collects nothing (a flush refused by a full ring must be repeated after
  its owner collects); then drop the heaps. A round that flushes and collects core by core
  can collect nothing while a later core's blocks are on their way. A cache that has
  stopped must never be the destination of a free.
- **A full return ring delays reclamation**: the batch stays with its sender, growing
  with later frees (it is a list through the freed blocks, so it cannot overflow), until
  a later send; a core that never flushes keeps other cores' memory.
- **Spans do not rebalance**: one core's span can run out while another's is idle.

## Not supported
Blocks over 4 KiB (the node heap at setup), alignment over 16, shrinking or growing spans,
returning memory to the provider.

## Verification
`tests/core_cache_test.cpp` (`core_cache_test`, also under linux-tsan and linux-asan):
classes, alignment and LIFO reuse; a span running out and recovering; a double free and a
foreign pointer panicking; remote frees in batches collected and reused by their owner;
a full ring deferring a batch, which goes at the next flush; four threads allocating and
passing blocks to each other for 20,000 rounds with every byte back at the end (over a
thousand remote frees). The mutation specs, each killed, are in `tests/mutations.json`.

## Benchmarks
`benchmarks/core_cache_bench.cpp` (`core_cache_bench`). 2026-12-09, Intel Core i7-4810MQ
(2.8 GHz, not pinned), clang 20 optimized (linux-clang), median of 5 per run, fastest of
3 runs, under the machine lock at a load average of 1.0 to 1.2:

| Benchmark | ns/op |
|---|---|
| allocate and free 64 bytes on its own core | 11.5 |
| free another core's block (batch of 32, sent and collected), per block | 14.6 |
| two threads allocate and free 64 bytes, each on its own core | 12.1 |

The last row was 43.6 ns before each core's cache was given a cache line of its own
(2026-12-09, same conditions; fastest of 5 runs): the caches sit in one array and each is
written on every allocation, so neighbours shared a line. The padding costs at most 63
bytes a core; one thread alone measured 11.5 and 10.8 ns before and after.

Beside `default_pool` and `malloc`, with blocks handed from one thread to another:
`research/core-cache/` (a comparison on a loaded machine, not a measurement).
