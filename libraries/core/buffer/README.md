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
- Lines of text out of packets cut anywhere, with a limit in bytes on the longest.

API: `vtr/buffer/lease.hpp` (`lease`, `static_storage`), `vtr/buffer/shared.hpp`
(`share`, `local_slice`, `shared_slice`), `vtr/buffer/chain.hpp` (`chain`),
`vtr/buffer/line_reader.hpp` (`line_reader`). Each header's comments are the reference.

Examples: `examples/buffer_example.cpp` (a header in front of a page),
`examples/buffer_camera.cpp` (memory lent out and given back), `examples/buffer_chat.cpp`
(one message for several readers), `examples/buffer_lines.cpp` (lines from strangers),
`examples/buffer_photo.cpp` (a photo saved from its packets) and
`examples/buffer_photo_test.cpp` (a test).

`pools` has ready-made pools that hand out leases. The address at which a device sees a
lease is `machine::dma_domain`'s (decision 0039), not this library's.

Untrusted input: yes, the text that `line_reader` cuts into lines
(`fuzz/line_reader_fuzz.cpp`).
Footprint gate: `buffer_footprint`.

## Files

- `include/vtr/buffer/lease.hpp`: `lease`, and `static_storage` to borrow one from.
- `include/vtr/buffer/shared.hpp`: `share`, slices and their two counts.
- `include/vtr/buffer/chain.hpp`: `chain`.
- `include/vtr/buffer/line_reader.hpp`: `line_reader`.
- `examples/photo.hpp`: the photo in packets that two of the examples share.

## Ownership, cancellation, allocation

A lease owns its storage until it is destroyed, `reset()` or `detach()`ed. Destruction
calls the release function given by the storage's owner (a pool, an allocator), which must
outlive the lease; `lease::lend` calls the owner's `give_back()` in its place, and a
borrowed lease has neither. `share()` consumes the lease, and the storage is released when
the last slice goes. Without room for the count the slice is empty, and the caller still
has the lease. A lease or slice has let go before the release function is called, so that
one may fill it again. Spans from `bytes()` borrow, and are invalid after the lease or
slice is released. Nothing waits, so nothing can be cancelled, and nothing allocates.

A chain owns its pieces until their bytes are consumed. One of no bytes is let go at once
and takes no place; one that a full chain refuses stays with the caller. A chain that was
moved from is empty.

A `line_reader` owns the lease it is made with, its room, and never a packet: a packet's
memory may go as soon as `next()` has returned nothing. A line is a view of the packet, or
of the room when it was cut, until the next call.

### Errors

Nothing throws. Asking for more room or bytes than there are, 4 GiB and more included, and
an index out of range are the caller's mistakes and panic. What a stranger's bytes can
bring about is an answer: a `share()` without room or memory (an empty slice), a full
`chain` (false) and a line that is too long (`too_long()`, after which the reader reads
nothing more).

### Concurrency

Leases and `local_slice` belong to one core. `shared_slice` may be copied across cores (an
atomic count); the bytes it views are immutable. The atomic count is instantiated only
where it is used.

## Limits and frames

Sizes, offsets and capacities are 32-bit: a lease or slice covers at most 4 GiB − 1 bytes
(`lease::borrow` asserts it). A lease is 40 bytes and a slice 16 on a 64-bit target. A
shared block gives up 40 bytes there, in front of the message or behind it; a message that
may fill its block to the end leaves them with `clear(share_headroom<Counter>)`. A
`chain<Slice, N>` holds N segments inline, and counts their bytes in a `std::size_t`: on a
32-bit target they stay below 4 GiB together, as memory does unless slices share it. A
`line_reader` is 48 bytes and its room, which is as large as the longest line it takes.
There are no coroutines.

## Known hazards

- **Borrowed spans outlive nothing.** `bytes()`, `spare()` and slice views are invalid
  once the storage has gone back; nothing detects a use after that (ASan does, in the
  tests). They survive a move of the lease. After `share()` the active region is still
  there, and the free room or trimmed bytes may hold the count.
- **A lease points into its storage.** What `borrow()` and `lend()` are given stays where
  it is and outlives the lease. `static_storage` is neither copied nor moved; a type of
  your own that lends out its members should not be either.
- **A small slice keeps its whole block.** `backing_capacity()` says how much; copy what
  is to be kept for long.
- **Shared storage goes home on any of its threads.** The release function of a
  `shared_slice`, a pool's or `give_back()`, runs on the one that drops the last slice. A
  pool or an owner for one thread cannot lend what will be shared across threads.
- **A line feed alone ends a line.** `line_reader` takes one without a carriage return, as
  most programs do. Where another program behind this one does not, a sender can hide a
  line from one of the two: refuse the line when `bare_line_feed()` says so.
- **A chain limits pieces, not bytes.** The same bytes fit or not depending on how the
  sender cut them. Text from strangers belongs in a `line_reader`, whose limit is in
  bytes.

## Not supported

- Growing a lease or slice (capacity is fixed by its storage).
- A chain of more than its N pieces.
- Writing to shared bytes (they are immutable by design).

## Verification

- `buffer_test` (27 cases): a lease's regions, growth at both ends and release; borrowed
  and lent leases, and what a release function may do; slices keep the storage until the
  last one goes, with both counts, and from four threads (under TSan on linux-tsan); where
  `share()` puts its count, for each room in front and behind and each alignment; a
  chain's find, copy and consume, its moves and copies, refused pieces and those of no
  bytes; the 4 GiB bound; the types' sizes.
- `buffer_line_reader_test` (7 cases): every text of up to seven letters, cut in every way
  under limits from 0 to 5, against a plain reference; which lines are views; a line too
  long; how a line ended; a reader without room. `buffer_line_reader_fuzz` has the same
  reference.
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
