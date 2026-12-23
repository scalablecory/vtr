# 0054: The stream contract: stream-owned operations, buffers given on receive, bytes lent on send

- Status: superseded by 0119
- Date: 2026-12-11
- Phase: ad-hoc branch `gap-review`; would replace `io::byte_stream` of decision 0011
  and the stream parts of decision 0053
- Governs: `hal/linux/uring/`, `hal/windows/rio/`, `libraries/io/async-io/`,
  `libraries/io/simulation/`, `libraries/net/http/`
## Context
The [M5 verdict](0119-m5-io-contract-verdict.md) rejects the measured replacement and
retains current local-token APIs and binding WRITE requirements. The numbered proposal
below is historical; current source and receive obligations remain explicitly open.

The owner (2026-12-11) asked for a best-in-class stream API that need not resemble
the project's current one: one contract the HTTP client is written against, that TCP
sockets, TLS and QUIC streams implement, at maximum performance. Then, on writing:
"when i write a buffer to a stream, i'd like to continue owning the [buffer].
basically, it is my responsibility to keep it alive until the write is done. when the
await is done, it means the buffer is reusable. i'd like to be able to have multiple
outstanding writes at once on a single stream. i'd like buffers to be sliceable --
imagine holding onto a very large buffer treating it as a ring buffer, and issuing
writes as they come in, slicing off of it."

`io::byte_stream` has the caller bring the buffer for a read (`read(lease)`), takes
ownership of a lease for every write, and ties each operation to the awaiting
coroutine. `plan/reviews/2026-12-11-gaps/06-streams.md` shows that every implementer
except the kernel-socket wrappers is a stateful object that already holds a queue of
received buffers and must keep sent bytes for a time only it knows. The current
contract makes them copy out of those queues, pins a buffer per idle connection on
kernel sockets, makes a timed-out read cancel a kernel operation (and lets it lose
data), and needs three write calls.

## Alternatives
- A. Keep `byte_stream`; add capabilities (decision 0053). Smallest change; keeps
  operation-per-call, its cancellation hazards and three writes.
- B. Fill and consume: the stream exposes a view of its buffered bytes, the reader
  says how much it used (.NET pipelines, Rust's buffered read). Good for parsing, but
  a view dies at the next call, so a layer that keeps received bytes must copy them.
- C. Returned buffers on read, owned buffers on write, one operation per call
  (Seastar's streams). Zero-copy, but cancellation still reaches the kernel, and a
  writer must give its memory away, which rules out writing slices of a buffer it
  keeps.
- D. The stream owns the operations. Reading takes a buffer from the stream's receive
  queue. Writing lends the caller's bytes until the await completes, with any number
  of writes outstanding. Parsing convenience and the send ring are helpers.

## Decision
D, subject to the prototype.

```cpp
template <class S>
concept stream = requires(S& s, std::span<const std::byte> bytes, write_option o,
                          cancel_token t) {
  { s.read(t) } -> awaiter_of<result<vtr::lease>>;
  { s.write(bytes, o, t) } -> awaiter_of<result<void>>;
  { s.buffers() } -> buffer_source;
  { s.close() } -> std::same_as<void>;
};
```

The principle behind the asymmetry: whoever knows the size and the moment owns the
memory. A receiver knows neither, so the stream supplies the buffer and gives it
away. A sender knows both, so it supplies the bytes and lends them.

**Reading**
- **1.** `read(token)`: the next received bytes as the active region of a lease that becomes
  the caller's. An empty lease is the end of the stream. It waits while the receive
  queue is empty. Canceling it is local: no bytes are lost, they stay queued.
- **2.** One read at a time (the owner, 2026-12-11): a stream does not support concurrent
  reads, since they have no meaningful order. Calling `read` or `read_into` while
  one is outstanding is a usage error and panics. Datagram sockets and block devices
  do support concurrent reads: each datagram is whole, and each block read names
  its own blocks.
- **3.** Flow control is the receive queue: a reader that stops reading stops the stream
  receiving (TCP window, no re-armed receive, withheld QUIC or HTTP/2 credit).
- **4.** A received lease is sliced by decision 0053's windows, views and counted parts.

**Writing**
- **5.** `write(bytes, option, token)`: sends all of `bytes` or fails. The bytes remain the
  caller's. They must stay valid and unchanged until the await completes.
- **6.** Completion means the stream holds no reference to the bytes: the memory is
  reusable. It is as early as the stream can make it (the kernel copied them; a
  zero-copy send's notification; sealed, for TLS; acknowledged, where a transport
  sends straight from the caller's memory; at once, where a stream copied a small
  write). It does not mean delivered.
- **7.** A write is issued when `write()` is called (confirmed by the owner, 2026-12-11) and
  takes its place in the stream's order then. Any number may be outstanding, from one coroutine or several. They are
  sent, and they complete, in the order issued. Writes outstanding together are sent
  as one operation where the system can.
- **8.** A pending write is its own awaiter, linked into a list on the stream: the stream
  stores nothing per write and imposes no limit on how many are outstanding.
- **9.** `write_option` keeps decision 0027's meaning, per write.
- **10.** Cancellation is a request. A write not yet started completes `canceled` with
  nothing sent. One in progress completes when the stream has let go of its bytes:
  fully sent, or failed with the stream's output not resumable.
- **11.** Abandoning a write is a usage error (the owner, 2026-12-11). A write that was
  issued must be awaited until it completes; destroying its awaiter while the write
  is outstanding (the awaiting coroutine destroyed, or the awaiter dropped unawaited)
  panics. The awaiter detects it in its destructor, since it is still linked into the
  stream. To stop early, request cancellation and await the write: it completes once
  the stream has let go of the bytes. `close()` completes every outstanding write
  with an error, each still to be awaited. Shutdown code therefore cancels and awaits;
  it does not destroy tasks that have writes outstanding.
- **12.** A failure after a write completed (the kernel had copied it; the wire failed) is
  reported by the next `read`, `write` or `drained`.
- **13.** A slice to write is a span. Nothing is split or counted.
- **14.** `buffers()`: the source of memory the stream sends best (a region registered with
  the ring, DMA-capable memory for a driver). The stream recognises it by address.
  Bytes from anywhere else are accepted at that backend's cost for foreign memory (a
  kernel copy; a copy into a registered buffer where the system requires one).

**Every operation**
- **15.** Abandoning an I/O operation is a usage error in general (the owner, 2026-12-11),
  not only for writes. An operation that was issued (`read`, `read_into`, `write`,
  and by the same rule accept, connect, datagram and block operations when their
  contracts are revisited) is awaited until it completes; destroying its awaiter
  first panics. Stopping early is cancel, then await. This replaces the rule in
  `concepts.hpp` that destroying a suspended awaiter abandons the operation, and
  with it the abandoned-operation machinery in every backend.

**Beside the concept**
- **16.** Optional capabilities, as concepts with helpers: `abort(code)` (QUIC and HTTP/2
  streams; a reset on TCP), `read_into(span)` (bytes at an address the caller chose; the span is lent until the
  await completes, which returns the count, under the same rules as a write's bytes),
  `drained()` (everything written has left).
- **17.** Helpers in `async-io`, over any `stream`: `io::reader` (contiguous views with
  `need`, `until`, `consume`, and `take` to split off a part without copying),
  `io::send_ring` (`reserve`, `commit`, `release` over one large lease from
  `buffers()`; releases are a head pointer, since writes complete in order),
  `io::acquire` and `io::acquire_region` (wait for memory), `io::any_stream` (type
  erasure, its own target), and adapters to and from `byte_stream` for migration.
- **18.** Datagram sockets take the same shape in a later record. Block devices keep their
  request-per-call contract (decision 0053).

## Consequences
- The architectural rule "the in-flight operation, not the caller's coroutine frame,
  owns I/O buffers" (CLAUDE.md) changes for writes: received buffers are owned
  leases; written bytes are lent until completion, and keeping them alive is the
  caller's duty. An abandoned write is caught (a panic); bytes freed or changed
  while a write is properly awaited are not, as no dangling reference is. The
  contract suite checks the stream's side: no byte of a write is touched after its
  completion, and an abandoned write panics. The
  rule's wording is changed in the commit that accepts this record.
- The kernel-socket streams become stateful: a small receive queue, a waiter, the
  pending-write list and the descriptors of the send in flight, in a table the
  backend owns. One receive armed per stream; pending writes batched per loop pass.
- `write`, `write_owned` and `write_gather` become one call; `io::gather` is no
  longer needed for streams. A gather write is two writes issued back to back.
- TLS and QUIC seal out of the caller's bytes into buffers of their own, one pass.
  They cannot seal in place, since lent bytes are immutable. On the native TCP
  without TLS, segments carry a slice of the caller's memory as their payload, and a
  write completes at the peer's acknowledgement: a round trip, which is why many
  writes may be outstanding and why callers release memory on completion instead of
  awaiting each write before producing the next.
- The consumer does not choose receive buffer sizes; `io::reader` compacts what a
  parser holds across reads.
- `http`, the stream contract suite and every stream implementation change; the
  adapters let them move one at a time. `http`, `uring`, `netstack` and `simulation`
  are preview libraries with declared milestones on the old contract: a breaking
  change to all four, recorded in their CHANGELOGs.
- A template client is instantiated once per stream type; `io::any_stream` trades
  that for an indirect call.
- TLS (phase 10) and QUIC (phase 11) should be written against this contract if it is
  accepted, which is the reason to decide before their stream adapters exist.

## Evidence
Historical acceptance test, now resolved by the negative measured verdict in
[0119](0119-m5-io-contract-verdict.md). The proposal required a prototype (the review's `08-next-steps.md`, "The I/O prototype"; formerly section J, "How to find
out whether it is right"): the concept, helpers and adapters; the simulator's and
`uring`'s streams on it, the latter with a buffer ring; the `http` server ported;
a TLS record adapter over it. Measured against main with `tools/perf/ab.py` on a quiet
machine: system calls and instructions per request, memory per idle connection, large
response throughput, on the kernel-socket and TAP compositions. Accept if per-request
cost does not regress and idle memory and system calls fall; otherwise decision 0053
stands alone.
