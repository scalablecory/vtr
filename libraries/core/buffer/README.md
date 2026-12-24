# buffer

Status: preview (0.4.0). Decision 0012.

Names: target `vtr::buffer`, include `<vtr/buffer/...>`, namespace `vtr`.

Bytes that travel with the duty to give their memory back: a lease has one owner, a slice
is one of several, and a chain is a row of either read as one string. Packets, disk blocks
and request bodies move through vtr as leases. Header-only and freestanding; it allocates
nothing and copies no bytes but where asked.
[USAGE.md](USAGE.md) shows it in use.

- A lease: a block of memory, the part of it in use, the room before and after, and the
  function that takes the block back.
- Slices: a lease made immutable and shared, with the count in the block itself; one count
  for a single core and one for several.
- A chain of up to N leases or slices, searched, copied from and consumed as one string.
- A bounded list of spans for a vectored write.

API: `vtr/buffer/lease.hpp` (`lease`, `static_storage`), `vtr/buffer/shared.hpp`
(`share`, `local_slice`, `shared_slice`), `vtr/buffer/chain.hpp` (`chain`, `io_vector`).
Each header's comments are the reference.

Examples: `examples/buffer_example.cpp` (a header in front of a page),
`examples/buffer_camera.cpp` (memory lent out and given back), `examples/buffer_chat.cpp`
(one message for several readers), `examples/buffer_photo.cpp` (a photo saved
from its packets) and `examples/buffer_photo_test.cpp` (a test).

`pools` has ready-made pools that hand out leases. The address at which a device sees a
lease is `machine::dma_domain`'s (decision 0039), not this library's.

Untrusted input: none.
Footprint gate: `buffer_footprint`.

## Files

- `include/vtr/buffer/lease.hpp`: `lease`, and `static_storage` to borrow one from.
- `include/vtr/buffer/shared.hpp`: `share`, slices and their two counts.
- `include/vtr/buffer/chain.hpp`: `chain` and `io_vector`.
- `examples/photo.hpp`: the photo in packets that two of the examples share.

## Ownership, cancellation, allocation

A lease owns its storage until it is destroyed, `reset()` or `detach()`ed. Destruction
calls the release function given by the storage's owner (a pool, an allocator), which must
outlive the lease; a borrowed lease has none. `share()` consumes the lease, and the
storage is released when the last slice goes. Spans from `bytes()` borrow, and are invalid
after the lease or slice is released. Nothing waits, so nothing can be cancelled, and
nothing allocates.

### Errors

Nothing throws. Asking for more room than there is, a `share()` without room for its count
and an index out of range are the caller's mistakes and panic. A full `chain` or
`io_vector` answers false; the chain has then destroyed the piece it was given, so ask
`full()` first.

### Concurrency

Leases and `local_slice` belong to one core. `shared_slice` may be copied across cores (an
atomic count); the bytes it views are immutable. The atomic count is instantiated only
where it is used.

## Limits and frames

Sizes, offsets and capacities are 32-bit: a lease or slice covers at most 4 GiB − 1 bytes
(`lease::borrow` asserts it). A lease is 40 bytes and a slice 16 on a 64-bit target. A
shared block gives up its first 48 bytes there (`share_headroom`). A `chain<Slice, N>` and
an `io_vector<N>` hold N segments inline. There are no coroutines.

## Known hazards

- **Borrowed spans outlive nothing.** `bytes()`, `spare()` and slice views are invalid
  once the lease or slice is released, moved or shared; nothing detects a use after
  that (ASan does, in the tests).
- **A small slice keeps its whole block.** `backing_capacity()` says how much; copy what
  is to be kept for long.
- **A full chain destroys what it refuses.** `push_back` takes its piece by value: ask
  `full()` first.
- **A moved-from chain keeps its size.** Its pieces are gone, but `size()`, `segments()`
  and `full()` answer as before, and `consume()` on it reads past the array. Do not use a
  chain that was moved from.
- **An empty lease stays in a chain.** One of no bytes takes a place, and `consume` frees
  it only when bytes behind it are consumed, so a loop over `segment(0)` that consumes
  what it finds never ends. Do not push one.
- **A chain limits pieces, not bytes.** The same bytes fit or not depending on how the
  sender cut them. Text from strangers belongs in a string with a limit of its own.
- **ThreadSanitizer reports `shared_slice`.** The last owner synchronizes through a fence,
  which it does not model, so a correct program shows a race.

## Not supported

- Growing a lease or slice (capacity is fixed by its storage).
- A chain of more than its N pieces.
- Writing to shared bytes (they are immutable by design).

## Verification

- `buffer_test`: a lease's regions, growth at both ends and release; borrowed leases never
  release; slices keep the storage until the last one goes, with both counts; the exact
  headroom `share()` needs; a chain's find, copy and consume over slices; the 4 GiB bound;
  the sizes of the types.
- `buffer_photo_test`: a chain of leases, with a message cut at each two places and a
  ninth piece.
- The examples' output, compared line for line.
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py buffer_bench`.

| Benchmark | ns/op |
|---|---|
| lease create+prepend+destroy | 0.4 |
| local slice copy+destroy | 4.3 |
