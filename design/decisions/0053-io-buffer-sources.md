# 0053: Buffer sources in the I/O contracts

- Status: superseded by 0119
- Date: 2026-12-11
- Phase: ad-hoc branch `gap-review`; amends decisions 0011 and 0012
- Historical companion: decision 0054, which proposed redesigning the stream contract. If it
  is accepted, it replaces this record's `buffered_read_stream`, "the general forms
  stay" and helper bullets; `buffer_source`, binding, slicing, region lookup and the
  block-device rule here are kept and used by it.
- Governs: `hal/linux/uring/`, `libraries/core/buffer/`, `libraries/io/async-io/`
## Context
The [M5 verdict](0119-m5-io-contract-verdict.md) accepts the source direction and
retains open implementation obligations; it rejects the tested parts representation
without discarding independent receive slicing. The numbered proposal below is retained
as historical context, not a claim of implementation or current acceptance.

In every I/O contract the caller supplies the buffer: `byte_stream::read(lease)` appends
received bytes to the lease's spare region, and writes send a lease the caller filled
(`libraries/io/async-io/include/vtr/io/concepts.hpp`). Protocol code gets its buffers
from a `vtr::buffer_pool` passed to it by name (`http::serve` takes two).

That shape blocks the fast path of every backend the project has or wants
(`plan/reviews/2026-12-11-gaps/`, `03-io-uring.md` and `04-io-backends.md`):

- io_uring buffer rings, which the owner requires: the kernel chooses the receive
  buffer when data arrives. The `uring` README declined them because the buffer would
  be "the ring's, not the caller's lease".
- A reader that must hand over a buffer before data exists pins one per idle
  connection. `http::connection` holds a `conn_pool` buffer for the connection's life.
- The native stack copies received TCP data into the caller's lease although the data
  already sits in a receive frame that is itself a lease.
- Windows Registered I/O accepts only buffers inside regions registered beforehand.
  io_uring's fixed buffers, Windows I/O rings and DMA under an IOMMU prefer or need the
  same.
- epoll and IOCP have no pool of their own and take any memory.

The owner's requirement (2026-12-11): the concepts are general, "so that things built
on top can be built in just one way", they "extract maximum performance", and nothing
pays for what it does not use.

Two existing facts make a small change sufficient. A `vtr::lease` is a unique owner
with a release function and context, so any owner can hand one out and get the storage
back. And `packet_device::receive` already may return different storage from the lease
passed in.

## Alternatives
- A. Keep caller-supplied buffers only; backends that need their own memory copy.
  No contract change. Gives up buffer rings' memory behaviour, zero-copy receive on
  the native stack, and makes Registered I/O a copy on every operation.
- B. Backend-supplied buffers only: remove `read(lease)`; every stream owns a pool.
  One way, but it forces a pool on backends that need none, breaks readers that
  assemble into their own storage (a request head across reads), and rewrites every
  consumer at once.
- C. A new buffer type for backend-owned memory (a handle with a buffer id and group).
  Carries the backend's detail through protocol code, and every layer would handle
  two buffer types.
- D. Leases stay the only buffer type. The stream names the source its buffers come
  from, offers a read that returns a lease from it, and keeps `read(lease)` as the
  general form. Capabilities are compile-time concepts with helpers, as
  `owned_write_stream` and `gather_write_stream` are.

## Decision
D.

- **1. `io::buffer_source`**: a concept for anything that hands out leases of one size.

  ```cpp
  template <class P>
  concept buffer_source = requires(P& p, std::uint32_t headroom) {
    { p.try_acquire(headroom) } -> std::same_as<vtr::lease>;  // empty when exhausted
    { p.buffer_size() } -> std::convertible_to<std::uint32_t>;
  };
  ```

  `vtr::buffer_pool` satisfies it unchanged. A backend's pool satisfies it over
  registered or DMA memory.

- **2. `io::buffered_read_stream`**: a `byte_stream` that supplies the buffer for a read.

  ```cpp
  template <class S>
  concept buffered_read_stream = byte_stream<S> && requires(S& s, cancel_token t) {
    { s.read_buffer(t) } -> awaiter_of<completion<std::size_t>>;
    { s.buffers() } -> buffer_source;   // a reference to the stream's source
  };
  ```

  - `read_buffer(token)` completes with a lease whose active region is the bytes
    received; status is their count. An empty lease with 0 is the end of the stream.
  - The lease is the caller's until destroyed, which returns the storage to the
    source. It has the headroom the source was configured with.
  - With no buffer available the read waits for one to be released. It does not fail
    and does not retry in a loop.
  - Cancellation: bytes already received are reported with their lease; otherwise the
    lease is empty and the buffer is back in the source before the completion is
    delivered. An abandoned read returns its buffer at terminal completion.
  - `buffers()` is where code above takes buffers it will write to this stream:
    acquire, fill, `write_owned`.

- **3. Binding.** The composition root gives a listener or a connected stream its source
  when it creates it; accepted streams inherit the listener's. Protocol libraries
  never name a pool type.

- **4. The general forms stay.** `read(lease)`, `write(lease)` and `write_owned(lease)`
  accept any lease on every backend. A backend that requires registered memory copies
  a foreign lease through one of its own buffers and counts it in its stats.

- **5. Helpers make it one way to write code.** `io::read_buffer(stream, fallback_source,
  token)` and `io::acquire(stream, fallback_source, headroom)` resolve with
  `if constexpr`: the stream's own capability when it has one, otherwise the fallback
  source with `read(lease)`. A build for one backend contains no other backend's path
  and no run-time flag.

- **6. Inline completion is part of the contract.** An operation may complete without
  suspending the caller (an awaiter whose `await_suspend` returns false). The sentence
  in `concepts.hpp`, "completions are delivered from the backend's poll(), never from
  inside the call that started the operation", is narrowed to: a coroutine other than
  the caller is never resumed from inside the call.

- **7. Datagrams** get the same pair (`receive_buffer`, `buffers()`) in a second step,
  and `send_segmented(lease, segment_size, endpoint)` for one buffer of equal-size
  datagrams. `packet_device` already has the semantics and is not changed.

- **8. Block devices** get `buffers()` only. The caller always chooses the memory, so
  there is no `read_buffer`; the source hands out buffers that meet the device's
  geometry (alignment, transfer size). Memory a device cannot use is refused with
  `invalid_argument`, not copied: block transfers are large and all-or-nothing.

- **9. Slicing** (the owner, 2026-12-11: easy, and without the cost of shared-pointer
  reference counting; analysis in the review's `05-buffers.md`). Three kinds:
  - a window: `trim_front`, `trim_back`, `set_region` on a lease one owns (exist);
  - a view: a span into a lease held elsewhere for at least as long (no cost);
  - a part: `l.split_front(n)` and `l.split_back(n)` return an independent lease
    over its own bytes (the front part keeps the headroom, the back the tailroom).
    Parts are ordinary move-only leases, so passing one costs nothing; the number of
    parts outstanding is kept in the source's per-buffer state (the byte
    `buffer_pool` already has), changed once at a split and once at a release,
    never atomically. The buffer returns to its source when the count reaches zero.
  To let any holder split, `lease` carries a pointer to a static two-entry table
  (`release`, `retain`) in place of its release function pointer; its size does not
  change. A borrowed lease splits for free. At most 255 parts per buffer.
  `basic_slice` stays for shared immutable bytes (one body sent on many connections).

- **10. Finding the region.** A backend maps a lease to its registered region by the
  lease's owner (a new accessor for the context pointer it already holds) or by
  address range; nothing is stored per slice.

## Consequences
- Bytes no longer accumulate in one buffer for a consumer that uses `read_buffer`.
  `http` parses a request head that arrived in one read in place; a head split across
  reads is copied into a connection buffer and continued with `read(lease)`, which is
  today's path.
- A lease the application holds is a resource the backend cannot use: a buffer absent
  from the kernel's ring, a receive frame the device cannot refill (it counts against
  the TCP receive window). Sources report exhaustion in their stats, and a consumer is
  bounded by the source's size.
- A lease is released on the core that owns its source (decision 0029). Debug builds
  check it.
- A source outlives its leases and the streams bound to it.
- The buffer size is the source's. A reader cannot ask for N contiguous bytes.
- `http::serve` loses its two pool parameters in favour of the stream's source (with
  the fallback for streams without one). A source-level API change in a preview
  library, recorded in its CHANGELOG.
- The abstraction is settled, by the project's rule, when the simulator, `uring` and
  the native stack pass the same new cases in `io/testing/stream_contract.hpp`: end of
  stream, cancellation with and without data, an abandoned read, exhaustion and
  recovery, release after close.
- Pay-for-use: a stream without the capability gains no field and no code. The
  capability's cost on a backend is its pool pointer, reachable through state the
  stream already holds (the ring, the stack).
- Creating a registered source can fail (locked-memory limits on Linux, the working-set
  quota on Windows). The composition decides whether that is fatal or it runs
  unregistered; the source's stats say which, and count bounce copies.
- Parts of one buffer stay on one core, as leases do.
- Not decided here: batched datagram receive, a byte-granular file contract, sending a
  file range to a stream, and how a second completion source wakes the blocking one.
  The review lists them (GAP-30); each needs its own record when its first backend is
  written.

## Evidence
Historical proposal evidence placeholder, superseded by the measured verdict in
[0119](0119-m5-io-contract-verdict.md): memory per idle connection and
per-request cost before and after on the kernel-socket and native compositions
(`tools/perf/ab.py`), and the contract suite passing on the three implementations.
