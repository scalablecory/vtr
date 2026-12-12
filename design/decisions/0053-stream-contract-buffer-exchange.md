# 0053: The stream contract as an exchange of owned buffers

- Status: proposed (not built, not measured; to be accepted or dropped on the
  prototype's numbers, see Evidence)
- Date: 2026-12-11
- Phase: ad-hoc branch `gap-review`; would replace `io::byte_stream` of decision 0011
  and the stream parts of decision 0052

## Context
The owner (2026-12-11) asked for a best-in-class stream API that need not resemble
the project's current one: one contract the HTTP client is written against, that TCP
sockets, TLS and QUIC streams implement, at maximum performance.

`io::byte_stream` has the caller bring the buffer (`read(lease)`) and ties each
operation to the awaiting coroutine. `plan/reviews/2026-12-11-gaps.md` section J shows
that every implementer except the kernel-socket wrappers is a stateful object that
already holds a queue of received buffers and must keep sent bytes for a time only it
knows (until sent, until acknowledged). The current contract makes them copy out of
those queues, pins a buffer per idle connection on kernel sockets, makes a timed-out
read cancel a kernel operation (and lets it lose data), makes a zero-copy send delay
its caller until the kernel's notification, and needs three write calls.

Decision 0052 answered part of this by adding a capability (`read_buffer`) beside the
existing calls. This record proposes the contract that results from starting over.

## Alternatives
- A. Keep `byte_stream`; add capabilities (decision 0052). Smallest change; keeps
  operation-per-call, its cancellation hazards and three writes.
- B. Fill and consume: the stream exposes a view of its buffered bytes, the reader
  says how much it used (.NET pipelines, Rust's buffered read). Good for parsing, but
  a view dies at the next call, so any layer that keeps bytes must copy them, and
  ownership cannot move down a stack.
- C. Returned buffers with one operation per call (Seastar's streams). Zero-copy, but
  cancellation still reaches the kernel and a write still waits for its completion.
- D. The stream is two bounded queues of owned buffers: `read()` pops the receive
  queue, `write()` pushes the send queue, and the stream, not the awaiter, owns the
  operations underneath. Parsing convenience is a helper over it.

## Decision
D, subject to the prototype.

```cpp
template <class S>
concept stream = requires(S& s, vtr::lease b, write_option o, cancel_token t) {
  { s.read(t) } -> awaiter_of<result<vtr::lease>>;
  { s.write(std::move(b), o, t) } -> awaiter_of<result<void>>;
  { s.buffers() } -> buffer_source;
  { s.close() } -> std::same_as<void>;
};
```

- `read(token)`: the next received bytes as the active region of a lease that becomes
  the caller's. An empty lease is the end of the stream. It waits while the receive
  queue is empty. Canceling it is local: no bytes are lost, they stay queued.
- `write(lease, option, token)`: the stream takes the lease and releases it when it
  no longer needs the bytes. It completes when the lease is accepted, in order, and
  waits while the send queue is full. `write_option` keeps decision 0027's meaning:
  buffers written with `none` may be held; `flush` sends what is queued, as one
  operation where the system can; `flush_and_shutdown_write` also finishes the
  stream's output. On failure the stream releases the lease; its output is not
  resumable.
- A failure after acceptance is reported by the next `read`, `write` or `drained`.
- `buffers()`: a `buffer_source` (decision 0052) whose leases carry the headroom and
  tailroom of every layer below and are sized to one unit of the layer below (a TLS
  record, a QUIC packet payload, a segment on the native stack), so each layer
  transforms in place and passes the same buffer on. Any other lease is accepted; a
  layer that cannot use it in place makes its one pass into a buffer of its own.
- Flow control is the queues: a reader that stops reading stops the stream receiving
  (TCP window, no re-armed receive, withheld QUIC or HTTP/2 credit).
- Optional capabilities, as concepts with helpers: `abort(code)` (QUIC and HTTP/2
  streams; a reset on TCP), `read_into(lease)` (bytes at an address the caller chose),
  `drained()` (everything written has left).
- Shared helpers in `async-io`, over any `stream`: `io::reader` (contiguous views
  with `need`, `until`, `consume`, and `take` to split off a part without copying),
  `io::write_all` (from a span, by copy), `io::acquire` (waits for a buffer),
  `io::any_stream` (type erasure, its own target), and adapters to and from
  `byte_stream` for migration.
- Slicing is decision 0052's (windows, views, parts). Datagram sockets take the same
  shape in a later record. Block devices keep their request-per-call contract.

## Consequences
- The kernel-socket streams become stateful: two small queues and two waiters per
  stream in a table the backend owns, one receive armed per stream, queued sends
  batched per loop pass. A few hundred bytes per connection that is not there today.
- The abandoned-operation and cancel-by-key machinery leaves the stream path (it
  stays for accept, connect, datagrams and block I/O until they are revisited).
- `write`, `write_owned` and `write_gather` become one call; `io::gather` is no
  longer needed for streams.
- The consumer does not choose receive buffer sizes; `io::reader` compacts what a
  parser holds across reads.
- `http`, the stream contract suite and every stream implementation change. The
  adapters let them move one at a time. `http`, `uring`, `netstack` and `simulation`
  are preview libraries with declared milestones on the old contract: this is a
  breaking change to all four, recorded in their CHANGELOGs.
- A template client is instantiated once per stream type; `io::any_stream` trades
  that for an indirect call.
- TLS (phase 10) and QUIC (phase 11) should be written against this contract if it is
  accepted, which is the reason to decide before their stream adapters exist.

## Evidence
None yet. The record is accepted only on a prototype (review section J, "How to find
out whether it is right"): the concept, helpers and adapters; the simulator's and
`uring`'s streams on it, the latter with a buffer ring; the `http` server ported;
a TLS record adapter over it. Measured against main with `tools/perf/ab.py` on a quiet
machine: system calls and instructions per request, memory per idle connection, large
response throughput, on the kernel-socket and TAP compositions. Accept if per-request
cost does not regress and idle memory and system calls fall; otherwise decision 0052
stands alone.
