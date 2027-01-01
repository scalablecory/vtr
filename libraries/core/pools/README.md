# pools

Status: preview (0.4.0). Decision 0113 (items 7 and 9).

Names: target `vtr::pools`, include `<vtr/pools/...>`, namespace `vtr`.

Buffers and objects of one size, lent out and given back by themselves. A buffer is lent
as a `lease` ([buffer](../buffer/README.md)), an object as a `pool_ptr`. Freestanding and
header-only, for one core. [USAGE.md](USAGE.md) shows it in use.

- `buffer_pool` over the caller's memory, or `fixed_buffer_pool<Size, Count>` with its
  own. `try_acquire(headroom)` returns a lease, `available()` says how many are left, and
  `can_lend()` whether one is left or the pool grows.
- `paged_buffer_pool<A>`: a `buffer_pool` that takes nothing until used, grows by slabs
  from an allocator and gives empty ones back but for one spare. Code that takes a
  `buffer_pool&` (the stack, the drivers, an arena's memory) takes it unchanged.
- `object_pool<T, A>`: objects built in place in the slots of a paged pool.
- `constexpr` constructors, so that a pool with static storage needs no initializer.
- Statistics: bytes reserved, live and cached, the high water, and what a limit refused;
  `in_use()`
  counts the buffers that are lent.
- In a Debug build (CMake's `Debug`, which defines `VTR_DEBUG_FILL`), a buffer that comes
  back is overwritten with 0xdd (`fill_returned`), and so is the free list's node when a
  buffer is lent: old bytes do not pass for new ones. Other builds have none of it.

API: `vtr/pools/buffer_pool.hpp`, `vtr/pools/paged_buffer_pool.hpp` (its `source()`
reaches an allocator with state), `vtr/pools/object_pool.hpp`.

Examples: `examples/pools_example.cpp` (a pool that grows), `examples/pools_village.cpp`
(a fixed number), `examples/pools_fireworks.cpp` (objects), `examples/pools_used.cpp` (old
bytes in a buffer) and `examples/pools_post_test.cpp` (a test).

Untrusted input: none.
Footprint gate: `pools_footprint`.

## Files
- `include/vtr/pools/buffer_pool.hpp`: `buffer_pool` (the acquire fast path, the release
  over caller memory, the growth hooks a derived pool sets), `pool_stats`,
  `fixed_buffer_pool`, and `fill_returned` with its `returned_byte`, which every provider
  of buffers calls on memory that comes back.
- `include/vtr/pools/paged_buffer_pool.hpp`: `paged_buffer_pool<A>` and `slab_stats`.
- `include/vtr/pools/detail/paged_buffer_pool_impl.hpp`: its members: growth, release,
  slabs and records taken and given back.
- `include/vtr/pools/object_pool.hpp`: `object_pool<T, A>`, `pool_ptr<T>`.
- `examples/post.hpp`: the mailbox that three of the examples share.

## Ownership, cancellation, allocation

A lease or `pool_ptr` returns its slot on destruction. Releasing a buffer that is not
leased, or a pointer the pool does not own, panics (checked ownership transitions). The
pool must outlive every lease it issued (asserted on destruction).

A paged pool's lease carries its buffer's slab, so a release checks the pointer against
that slab's buffers (a pointer that is not one of them panics) and the buffer's state byte
(a second release panics). A paged pool's allocator outlives it; the pool's destructor
gives every slab back.

### Errors

**Without memory the program ends** (decision 0295): a pool over caller memory with every
buffer lent says `out of memory: buffer pool, N bytes`, a growing one's allocator says it
for itself. So a lease needs no look. Only a growing pool over an allocator with a limit
(`alloc::limited`) refuses: an empty lease or handle, counted in
`stats().acquire_failures` and `slabs().refusals`. The library throws nothing. Releasing
what was not leased, or destroying a pool with leases outstanding, panics.
`object_pool::acquire` lets the constructor's exception through and gives the slot back
first.

### Concurrency

Single core, no synchronization. `alloc::default_pool` (`allocators`) takes a block back
from any core.

### Allocation

`buffer_pool` and `fixed_buffer_pool`: none after construction; capacity is fixed.

`object_pool<T, A>`: a `paged_buffer_pool<A>` of `sizeof(T)`-byte buffers, so what follows
holds for it: nothing at construction, a slot of `sizeof(T)` rounded to 64 bytes, slabs
taken on `acquire` and given back with one spare. A limit's refusal is an empty handle
with nothing constructed; a constructor that throws gives its slot back first.

`paged_buffer_pool<A>`: nothing at construction. A slab is a run from `A` holding buffers
and nothing else, sized to the stride (the buffer's size rounded to 64 bytes): a stride of
at most `large_stride` (8 KiB) shares the smallest power-of-two run of pages that holds
`slab_buffers` (4) of them, a page at least (`slab_count`: 32 buffers of 128 bytes in a
page, 12 of 320 bytes, 4 of 2 KiB in 8 KiB, 4 of 4 KiB in 16 KiB, 4 of 8 KiB in 32 KiB). A
larger buffer is a slab of its own, a run of exactly its stride (a 128 KiB buffer costs
128 KiB of the page heap). Every slab's header (48 bytes on a 64-bit target) and its state
bytes, one a buffer, are a record of `detail::slab_record_bytes` (112 on a 64-bit target)
from `alloc::default_pool`, the program's bucketed pool, shared with everything else that
allocates there; a record freed on another CPU goes back through that pool's cross-CPU
inbox. An empty pool takes a slab on `try_acquire`. A slab with no buffer leased goes back
to `A` once the pool's other free buffers fill a slab; otherwise it is kept as the one
spare, which a later release gives back under the same rule. A buffer that comes back
while the current slab has none free is the next one lent, wherever it lies; until then
its slab stays. An idle pool holds its current slab, at most that spare, and their
records: a used pool of 128-byte buffers keeps a page, one of 2 KiB buffers 8 KiB.

## Limits and frames

Fixed limits: the count and buffer size given at construction (`fixed_buffer_pool<Size,
Count>`); a paged pool and an object pool have no count, only their buffer size; blocks
aligned to 64 bytes, so an object pool refuses (at compile time) a type aligned beyond 64.
No coroutines, no frames.

## Known hazards

- **An empty fixed pool ends the program.** When somebody else decides how many buffers
  are out at once, as a stranger who sends packets does, ask `available()` before you take
  one, or bound the work.
- **A buffer comes back with its old bytes.** Nothing clears it, so an `append(n)` whose
  bytes are then not written shows, or sends, what the last borrower wrote. A buffer that
  nobody used yet starts with the free list's addresses. A Debug build overwrites both, to
  find the mistake; it is no protection. A file compiled without `VTR_DEBUG_FILL` in a
  program that has it elsewhere only loses that diagnostic.
- **An object pool is slow with 100,000 objects alive.** When any of them goes back, it
  takes two to three times as long as `new` for objects of 20 bytes, and up to two fifths
  longer for larger ones. About half of the time is the processor looking up addresses:
  the pool's memory comes in pages of 4 KiB. `vtr::gheap` is the quickest there. A queue
  is slow too once it outgrows the cache: with 100,000 objects of 1500 bytes, the oldest
  going back, 23 to 34 ns against 17 ([USAGE.md](USAGE.md#lend-out-objects) has the
  numbers).
- **A second release after the slab went back.** A paged pool checks a release against
  the slab its lease names. A second release of a buffer whose slab was given back in
  between reads memory the pool no longer holds: it is detected only while the slab is
  held (a pool over caller memory detects it always).
- **A paged pool's count and owns.** Its `count()` changes as it grows and gives slabs
  back, and `owns()` through a `buffer_pool&` is false for its buffers
  (`paged_buffer_pool::owns` walks its slabs).

## Not supported

- Giving a buffer back on another core: send it home through one of `sync`'s rings, or
  take the memory from `alloc::default_pool`.
- Variable-sized buffers within one pool (use pools of different sizes).
- Taking an object out of its handle (`create`/`destroy` by raw pointer): a slot's release
  needs its slab, which only the handle carries.

## Verification

[tests/README.md](tests/README.md) has the evidence, case by case.

- `pools_test` (15 cases): an empty pool's end, reuse, accounting, a Debug build's
  overwriting, and releases that panic.
- `pools_object_test` (8 cases): growth, an allocator's limit, a throwing constructor.
- `pools_paged_test` (31 cases): slab sizes, growth and give-back, buffers that go back in
  random order, a limit, no memory, releases that panic.
- The examples' output, compared line for line.
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-28, Ryzen 9 5950X (32 hardware threads, WSL2, not pinned), linux-clang, the
fastest of 5 runs under the machine lock, 1-minute load 0.95 to 0.98
(`tools/bench/collect.py pools_bench`):

| Benchmark | ns/op |
|---|---|
| acquire, fill 1460 B, prepend 54 B of headers, release | 13.9 |
| acquire, move through 4 layers, release | 18.9 |
| acquire and release, `fixed_buffer_pool` | 3.6 |
| acquire and release, `paged_buffer_pool` (the current slab has room) | 5.2 |
| `paged_buffer_pool` takes a slab and gives one back | 66.7 |
| `object_pool` acquire and release (the current slab has room) | 5.2 |
| `object_pool`, any of 100,000 objects of 20 bytes goes back, another is made | 50.5 |
| `new`, the same | 18.8 |

The rows of 6 ns and less are good to about 1 ns: on other days the same benchmarks
measured 4.4, 4.7 and 5.7.

With 1000 objects of 20 bytes alive, any of which goes back, `object_pool` takes 9 to 14
ns and `new` 9 to 10. The loop around the pool decides where in that range it is: this
benchmark, which picks the next object with a multiplication, has 8.6 against 9.5, and
`research/object-pool-order/op_fair.cpp`, which divides, 12 to 14 against 10. So the pool
is about as quick as `new` there, and neither is reliably ahead. The usage guide has more
sizes, and `research/object-pool-order/` all of them.

Instructions per operation (2026-12-16, `tools/perf/insn.py`, callgrind, linux-clang; a
count the load does not change):

| Benchmark | instructions |
|---|---|
| acquire, fill 1460 B, prepend 54 B of headers, release | 172.2 (223.2 before the free nodes carried their state byte) |
| acquire and release, `fixed_buffer_pool` | 61.1 (acquire 25, release 36) |
| acquire and release, `paged_buffer_pool` (the current slab has room) | 65.7 (2026-12-17) |
| `paged_buffer_pool` takes a slab and gives one back (5 acquires and releases of 2 KiB, 2026-12-17) | 932.9 |
| `object_pool` acquire and release of a 16-byte object (the current slab has room, 2026-12-17) | 65.8 (release 40, the rest inlined) |

A slab's own cost (taking it with its record, threading its buffers, giving both back) is
about 290 instructions in the slab benchmark's profile; at 2 KiB a slab holds four
buffers, so a loop that takes and gives back a slab per slab's worth pays 186.6
instructions a buffer, against 132.4 when a slab held 32 (4,367.9 for 33 acquires and
releases).

The acquire is the same inline code for both pools; a paged release checks the pointer
against its slab and decides on the spare.
