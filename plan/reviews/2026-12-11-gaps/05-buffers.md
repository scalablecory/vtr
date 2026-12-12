# Gap review: registered buffers and slicing

Part of the [gap review of 2026-12-11](README.md).

The owner asked (2026-12-11) for analysis of "stream, datagram, block device apis with
registered buffers. how each OS wants to use and restrict registered buffers use might
be a little different. the user should be able to slice these buffers easy. slicing
shouldn't cost shared_ptr reference counting."

This file is that analysis. It is the buffer layer under the stream contract
([06-streams.md](06-streams.md)) and the parsing design
([07-parsing.md](07-parsing.md)), and the background to decision 0052 (proposed).

Status: analysis, nothing built or measured. The project's side was read from the
source (`lease.hpp`, `shared.hpp`, `chain.hpp`, `gather.hpp`, `block.hpp`,
`buffer_pool.hpp`). The operating systems' side is from memory of their
documentation; "To verify" lists the claims the design leans on.

## Contents

- [What each system means by a registered buffer](#what-each-system-means-by-a-registered-buffer)
- [Slicing without shared-pointer costs](#slicing-without-shared-pointer-costs)
- [How a backend finds the region](#how-a-backend-finds-the-region)
- [Datagrams](#datagrams)
- [Block devices](#block-devices)
- [What a buffer source hides and what it says](#what-a-buffer-source-hides-and-what-it-says)
- [Changes this implies](#changes-this-implies)
- [To verify](#to-verify)

## What each system means by a registered buffer

| | Registration unit | How an operation names memory | Restrictions that reach the API | When memory comes back |
|---|---|---|---|---|
| io_uring fixed buffers | a table of regions per ring, each pinned once | region index plus an address and length anywhere inside it | per ring (one per core here); counts against locked-memory limits; a fixed table size; only some operations take them (fixed read and write, zero-copy send) | when the operation completes; a zero-copy send, at its later notification |
| io_uring buffer rings (GAP-26) | a group of equal-size buffers the kernel picks from | the kernel names the buffer in the completion | whole buffers only, unless the ring is incremental (kernel 6.12), where a receive uses part of a buffer and the next continues behind it | when user space puts the buffer back |
| Windows Registered I/O | a region, giving a buffer id | buffer id plus offset and length | **every** buffer in **every** operation, the datagram's address included; one data buffer per operation (no gather); per-socket queue sizes fixed at creation; locked memory | when the operation completes |
| Windows I/O rings | a table of regions per ring | region index plus offset, or a plain address | files only (to verify); unbuffered files need sector alignment | when the operation completes |
| IOCP, epoll | none | any address | none (pages are pinned or copied per operation) | when the operation completes |
| Native drivers (virtio, NVMe, NICs) | DMA-capable memory: known physical address, reachable by the device, mapped if there is an IOMMU | physical address and length per descriptor | device limits on address width, segment count and alignment (NVMe wants page-aligned segments after the first); cache maintenance per range when DMA is not coherent | when the device returns the descriptor |
| AF_XDP (GAP-7) | one region cut into equal chunks | offset into the region | whole chunks circulate through fill and completion rings | when the chunk comes back on a ring |

Two patterns hold across all of them, and the design rests on them:

1. **An operation names a sub-range**: (region, offset, length), or an address inside
   a known region. No system requires an operation to use a whole registered buffer.
   So a slice costs nothing at the system boundary, provided the backend can get from
   a pointer to its region.
2. **Recycling is by whole unit**: a buffer-ring buffer, an AF_XDP chunk, a posted
   receive frame or a pool buffer goes back whole, once nothing uses any part of it.
   This is the only place where "how many slices are alive" matters.

**No system has a buffer type of its own.** Each registers ordinary memory the
process allocated and gives it a name. One region can therefore carry several names
at once, which is what makes a socket-to-file path possible without a copy
([06-streams.md](06-streams.md#a-socket-into-a-file)).

## Slicing without shared-pointer costs

What makes `shared_ptr`-style slices expensive: an atomic increment and decrement on
every copy, a control block to chase, and copies made implicitly while passing
buffers down a stack. The project's own `basic_slice` (`shared.hpp`) avoids the
atomics with `local_count`, but it is still copyable and counted per copy, keeps its
control block in the buffer's headroom (which protocol headers want), and makes the
bytes immutable. Nothing outside the buffer library uses it today.

Three kinds of slice cover the uses, in order of cost:

| Kind | What it is | Cost | Use |
|---|---|---|---|
| **Window** | moving the active region of a lease you own: `trim_front`, `trim_back`, `set_region` (exist) | two integer stores | sequential work on one buffer |
| **View** | a `std::span` into memory someone else keeps alive for at least as long | none | parsing; **every write** (the stream contract lends the caller's bytes); datagrams of a coalesced receive processed before the buffer is dropped |
| **Part** | a lease split in two, each an independent owner of its own bytes | one non-atomic increment at the split, one decrement when a part is dropped; **nothing when a part is moved or passed** | pieces of one **received** buffer with different lifetimes: pipelined requests, a body handed on while parsing continues, block-cache pages cut from a large buffer |

Since the stream contract's writes lend spans, slicing for sending is always a view
and costs nothing: the ring buffer the owner described ("holding onto a very large
buffer treating it as a ring buffer, and issuing writes as they come in, slicing off
of it") needs no count at all. Parts exist for the receive side, where the stream
gave a buffer away and its pieces go different ways.

The part's design:

- **A part is an ordinary `vtr::lease`**, move-only as every lease is. Because it
  cannot be copied, there is no count traffic when it travels: the count changes
  only when the number of parts changes. That is the difference from a shared
  pointer, where every hand-off is a copy.
- **The count lives in the source, not in the buffer.** `buffer_pool` already keeps
  one state byte per buffer (free or leased) and already touches it on every
  release. That byte becomes "parts outstanding": 0 is free, 1 is a whole lease, more
  after splits. Release decrements, and at zero returns the buffer to the free list
  or to the kernel's buffer ring. No control block, no headroom used, no new cache
  line touched on release, no atomics (a lease is released on its source's core:
  decision 0029).
- **Each part owns its own range.** `l.split_front(n)` returns a lease over the
  first `n` bytes of the active region together with the headroom in front; `l`
  keeps the rest and the tailroom. Neither can reach the other's bytes, so parts
  stay mutable (in-place decryption), unlike `basic_slice`.
- **Any holder can split, without knowing the source.** For that the lease needs a
  "one more part" hook beside its release function. Replacing the release function
  pointer with a pointer to a small static table (`release`, `retain`) keeps the
  lease the same size and costs one extra load from a table that is always in
  cache. A borrowed lease (no owner) splits for free.
- **Limits.** 255 parts per buffer with a byte; a split beyond it fails and the
  caller copies. Parts of one buffer stay on one core. Debug builds check both.

`basic_slice` keeps one legitimate use: the same immutable bytes referenced by many
operations at once (one cached response body sent on many connections). That is
sharing, not slicing, and a count is inherent in it; it stays non-atomic and should
be counted per cached object, not per send.

## How a backend finds the region

A backend must turn memory into (region, offset) or treat it as foreign. Two cheap
ways, used together:

- **By owner**, for a lease: it carries its source's context pointer, so "is this
  mine, and which region" is one pointer comparison (an accessor on `lease` is
  needed; the field exists).
- **By address**, for spans, parts and views: a backend has a handful of regions, so
  a range check is a few comparisons. The offset is a subtraction.

Neither stores anything per slice. Memory that matches no region is foreign. What
that costs is the backend's to say: a kernel copy on io_uring and epoll (which is
what an ordinary send does anyway), a copy into a registered buffer on Registered
I/O and for a driver that needs DMA-capable memory.

## Datagrams

- **One datagram, one buffer** is the base case. The source bound to a datagram
  socket has buffers sized for the largest datagram, which need not be the stream
  source's size; binding per socket (decision 0052) allows that.
- **Concurrent receives are fine** (the owner, 2026-12-11): each datagram is whole,
  so order between readers does not matter, unlike on a stream.
- **Coalesced receives.** With receive offload one buffer holds several datagrams of
  one size from one peer. The completion reports the segment size; the consumer
  walks it with views if it processes in place (QUIC decrypts in place and copies
  stream data out), or splits parts if it must keep some.
- **Segmented sends.** One buffer of N segments with a segment size, as
  `segmenting_packet_device::try_transmit_segmented` already expresses for frames:
  `send_segmented(bytes, segment_size, endpoint)`, falling back to a loop of sends
  where the system has no offload.
- **Registered I/O's address rule** (the peer address must sit in registered memory)
  stays inside the backend: a small registered array beside its operation slots.
  It must not leak into `datagram_info`.

Datagram sockets should take the stream contract's shape (buffers given on receive,
bytes lent on send) in a record of their own; that record is not written.

## Block devices

Block I/O differs from streams in ways that change the answer:

- **The caller always knows the size and wants specific memory** (a cache page, a
  file's buffer). There is no "the backend picks the buffer when data arrives". By
  the stream contract's principle (whoever knows the size and the moment owns the
  memory), block reads and writes should lend the caller's memory:
  `read_blocks(lba, count, span)` and `write_blocks(lba, span)`. Decision 0051
  (proposed) passes a lease in and gets it back; changing it is noted here and not
  yet written into a record.
- **Concurrent operations are fine** (the owner, 2026-12-11): each names its own
  blocks.
- **Alignment is the binding restriction**, not registration: unbuffered files on
  Linux and Windows need the address, length and offset aligned to the device's
  block; NVMe wants page-aligned segments. `block_geometry::buffer_alignment` and
  `max_transfer_blocks` already carry this. A source bound to a block device hands
  out buffers that meet its geometry, and a split at a multiple of the alignment
  keeps both parts valid, which is how a cache cuts pages from a large registered
  buffer.
- **Foreign memory should be refused, not copied.** For streams a hidden copy of a
  kilobyte is a tolerable fallback. For block devices transfers are large, the
  contract is all-or-nothing, and code that takes its buffers from `dev.buffers()`
  never presents foreign memory. On hosted backends aligned foreign memory still
  works through the unregistered operation; on a native driver memory that is not
  DMA-capable fails with `invalid_argument`, as misalignment does now.
- **Registration is long-lived here.** A filesystem cache holds its buffers for the
  life of the mount; that is locked memory by design, and the source's size is the
  cache's budget.

## What a buffer source hides and what it says

Differences the caller must not see: how a region is named (index, id, physical
address), per-ring versus process-wide registration, the kernel's table limits,
whether zero-copy applies.

Things the source must expose because they are real limits:

- its buffer size, count and alignment;
- that creating it can fail: registration is bounded by locked-memory limits on
  Linux and by the working-set quota on Windows. A hosted composition decides at
  start-up whether that is fatal or it runs unregistered; the source reports which,
  in its stats;
- exhaustion and copy counters, so a misfit between a composition and its backend
  shows up as a number.

## Changes this implies

1. `lease` gains `split_front(n)` and `split_back(n)` and an owner accessor; its
   release hook becomes a two-entry static table (`release`, `retain`). Size
   unchanged; to be confirmed with `sizeof` in the footprint check.
2. `buffer_pool`'s state byte becomes a part count; its release accepts a pointer
   anywhere inside a buffer.
3. Block devices get `buffers()`; datagrams get `send_segmented`.
4. `basic_slice` is left as it is and documented as the tool for shared immutable
   bytes, not for slicing.
5. A benchmark in `buffer`: split and release against `basic_slice<local_count>`,
   `basic_slice<atomic_count>` and `std::shared_ptr`, so the claim has numbers.

## To verify

- io_uring: which operations accept registered buffers on the kernels targeted
  (fixed read and write, zero-copy send; gathered forms are newer), table limits,
  how registration is accounted against memory limits today, and whether one region
  can be a buffer ring and a fixed buffer at once.
- Registered I/O: that buffer ids are usable from any socket of the process, the
  exact rule for the address buffer, behaviour of deregistration with operations
  pending, and whether it combines with the UDP offloads.
- Windows I/O rings: the operation list (files only or not), and write support by
  Windows version.
- NVMe and virtio-blk: the segment alignment rules the native drivers will impose,
  against `block_geometry` as it is.
- That replacing the release pointer with a table pointer does not slow the release
  path measurably (`buffer_bench`).
