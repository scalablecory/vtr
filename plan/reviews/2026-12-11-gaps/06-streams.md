# Gap review: the stream contract

Part of the [gap review of 2026-12-11](README.md).

The owner asked (2026-12-11): "think outside the box. what is a truly best-in-class
API for this. it doesn't need to look like an existing API, even the APIs that already
exist in the project, but it should learn from them. i want our http client to work
against one stream api and get maximum performance. i want TLS to be able to implement
the stream api. and QUIC streams. TCP sockets."

This file is the answer as it stood at the end of the discussion. It is recorded as
decision 0054 (proposed). It builds on the buffer layer in
[05-buffers.md](05-buffers.md); parsing on top of it is in
[07-parsing.md](07-parsing.md).

Status: a design, not built and not measured. It replaces `io::byte_stream`, the
contract M1 to M3 were declared on, so it is to be accepted or dropped on a
prototype's numbers ([08-next-steps.md](08-next-steps.md)).

## Contents

- [The contract in brief](#the-contract-in-brief)
- [Why the current contract does not fit](#why-the-current-contract-does-not-fit)
- [Reading](#reading)
- [Writing](#writing)
- [Rules for every operation](#rules-for-every-operation)
- [The send ring](#the-send-ring)
- [How each implementer meets it](#how-each-implementer-meets-it)
- [Through the layers](#through-the-layers)
- [A socket into a file](#a-socket-into-a-file)
- [Optional capabilities and helpers](#optional-capabilities-and-helpers)
- [Compared with the alternatives](#compared-with-the-alternatives)
- [What it costs](#what-it-costs)
- [What the owner decided, and what is still proposal](#what-the-owner-decided-and-what-is-still-proposal)

## The contract in brief

```cpp
template <class S>
concept stream = requires(S& s, std::span<const std::byte> bytes, io::write_option o,
                          io::cancel_token t) {
  { s.read(t) }            -> awaiter_of<io::result<vtr::lease>>;  // a buffer, now yours
  { s.write(bytes, o, t) } -> awaiter_of<io::result<void>>;        // your bytes, lent
  { s.buffers() }          -> io::buffer_source;                   // where send memory should come from
  { s.close() }            -> std::same_as<void>;
};
```

**The stream owns the operations; buffers are given on receive and lent on send.**

One principle explains why the two halves differ: *whoever knows the size and the
moment owns the memory.* A receiver knows neither how much will arrive nor when, so
the stream supplies the buffer and gives it away. A sender knows both exactly, so the
sender supplies the bytes and lends them until the write completes.

## Why the current contract does not fit

Look at where received bytes are just before the application gets them, and how long
sent bytes must stay alive:

| Implementer | Received bytes sit in | Sent bytes must stay alive until |
|---|---|---|
| TCP, native stack | receive frames queued on the connection | the peer acknowledges them |
| TCP, io_uring with a buffer ring | buffers the kernel filled, reported whether or not anyone is reading | the send completes; a zero-copy send, a later notification |
| TCP, Registered I/O | buffers posted to the socket beforehand | the send completes |
| TCP, epoll or IOCP | the kernel, until a buffer is fetched for them | the kernel has copied them |
| TLS | the stream below, as ciphertext, decrypted where it lies | sealed into a record and passed down |
| QUIC stream | decrypted packets, possibly out of order, queued until in order | the peer acknowledges them, since they may be retransmitted |
| HTTP/2 stream | the connection's frames, queued per stream | the connection has framed and sent them |

Every implementer already holds a queue of received buffers, and each knows, as the
caller cannot, when sent bytes are no longer needed. `io::byte_stream` fights both:

- `read(lease)` makes the caller bring a buffer, so the implementer copies out of
  the queue it already has (native TCP, QUIC, HTTP/2) or pins a buffer per idle
  connection (kernel sockets; the HTTP server holds one per connection today).
- An operation belongs to the awaiting coroutine. A read with a timeout cancels a
  kernel operation and can lose bytes ("Destroying a read that already took data
  loses that data with its lease", `netstack` README).
- There are three write calls (`write`, `write_owned`, `write_gather`), because the
  one question that matters, who keeps the bytes and for how long, is answered three
  ways.

The kernel-socket streams are the outliers: thin wrappers that start one kernel
operation per call. Everything else is a stateful object with queues. The proposal
makes that the contract and brings the kernel-socket streams to it.

## Reading

```cpp
io::result<vtr::lease> r = co_await s.read(token);
vtr::lease buf = std::move(*r);            // empty lease: end of stream
```

- **The stream picks the buffer and the size.** The caller gets what the stream
  already holds: the kernel-chosen buffer on io_uring, the receive frame trimmed to
  its payload on the native stack, the decrypted record from TLS, reassembled data
  from QUIC. No copy at any layer.
- **The buffer is the caller's.** A move-only lease; dropping it returns the memory.
  It can be cut into independently owned parts ([05-buffers.md](05-buffers.md)).
  Nothing is pinned while a connection is idle.
- **Not reading is the backpressure.** The receive queue is bounded; a reader that
  stops reading stops the stream receiving (TCP window, no re-armed receive,
  withheld QUIC or HTTP/2 credit).
- **A timeout is local.** `read()` waits for the queue, not for a kernel operation,
  so giving up costs no system call and loses nothing: the bytes stay queued.
- **One read at a time** (the owner, 2026-12-11: "concurrent reads shouldn't be
  supported for streams"). Concurrent reads have no meaningful order. A second
  `read` or `read_into` while one is outstanding is a usage error and panics.

## Writing

```cpp
auto r = co_await s.write(bytes, io::write_option::flush, token);   // bytes: std::span<const std::byte>
```

The owner specified this half (2026-12-11): "when i write a buffer to a stream, i'd
like to continue owning the [buffer]. basically, it is my responsibility to keep it
alive until the write is done. when the await is done, it means the buffer is
reusable. i'd like to be able to have multiple outstanding writes at once on a single
stream. i'd like buffers to be sliceable".

- **The bytes stay the caller's.** They must remain valid and unchanged until the
  await completes. All of them are sent, or the write fails.
- **Completion means reusable.** The stream holds no reference to the bytes any
  more. That is as early as each stream can make it: the kernel copied them (an
  ordinary send), the kernel's notification (a zero-copy send), sealed (TLS),
  acknowledged by the peer where a transport sends straight from the caller's memory
  (native TCP, QUIC), or at once where a stream chose to copy a small write. It
  never means delivered; `drained()` is for that.
- **A write is issued when `write()` is called**, not when it is awaited (confirmed
  by the owner), and takes its place in the stream's order then.
- **Any number may be outstanding**, from one coroutine or several. They are sent,
  and they complete, in the order issued. The stream stores nothing per write: each
  pending write is its own awaiter, linked into a list on the stream.
- **Writes outstanding together are sent together**, as one operation where the
  system can (`sendmsg`, deferred sends with one commit on Registered I/O, one TLS
  record, one QUIC packet). A gather write is two writes issued back to back, so
  `write_owned`, `write_gather` and `io::gather` are not needed for streams.
- **`write_option`** keeps decision 0027's meaning per write: `none` may be held,
  `flush` sends what is pending, `flush_and_shutdown_write` also ends the output.
- **Slicing is free.** A slice is a span; nothing is split or counted.
- **`buffers()` is where send memory should come from** for the fast path: memory
  registered with the ring, or DMA-capable for the driver. The stream recognises it
  by address. Bytes from anywhere else are accepted at that backend's cost for
  foreign memory.
- **A failure after completion** (the kernel had copied the bytes, then the
  connection failed) is reported by the next `read`, `write` or `drained`, as on any
  socket.

## Rules for every operation

- **Abandoning an I/O operation is a usage error** (the owner, 2026-12-11:
  "abandoning an I/O should be a usage error in general"). An operation that was
  issued is awaited until it completes. Destroying its awaiter first, because the
  awaiting coroutine was destroyed or the awaiter was never awaited, panics: the
  awaiter finds itself still linked into the stream in its destructor.

  The case this closes: a coroutine suspended in `co_await s.write(buf)` with `buf`
  in its own frame is destroyed by a shutdown; the frame is freed while the kernel
  or the TCP stack is still reading those bytes.
- **Stopping early is cancel, then await.** Cancellation is a request. An operation
  not yet started completes `canceled`; one in progress completes when the stream
  has let go of the caller's memory. `close()` completes every outstanding operation
  with an error, each still to be awaited. Shutdown code cancels and awaits; it does
  not destroy tasks that have operations outstanding.
- This replaces the rule in `concepts.hpp` ("destroying a suspended awaiter abandons
  the operation") and, with it, the abandoned-operation machinery in every backend.
  It applies to accept, connect, datagram and block operations when their contracts
  are revisited.
- **What cannot be caught:** freeing or changing lent bytes while their write is
  properly awaited. The contract suite checks the stream's side: it touches no byte
  after a completion, and an abandoned operation panics.

## The send ring

The owner's picture: "holding onto a very large buffer treating it as a ring buffer,
and issuing writes as they come in, slicing off of it."

```cpp
io::send_ring ring(co_await io::acquire_region(s.buffers(), 1 << 20, t));

for (;;) {
  std::span<std::byte> room = ring.reserve(n);        // contiguous free space
  std::size_t k = produce_into(room);
  std::span<const std::byte> out = ring.commit(k);    // a slice of the ring
  pending.spawn(send(s, ring, out));                  // issue it; do not wait
}

vtr::task<void> send(S& s, io::send_ring& ring, std::span<const std::byte> out) {
  auto r = co_await s.write(out, io::write_option::flush);
  ring.release(out.size());                           // completions arrive in order
}
```

- Writes complete in the order issued, so releasing is a head pointer moving
  forward: no free list, no count.
- The ring is the send buffer. On the native TCP and on QUIC the transport sends
  straight from it and completes writes as the peer acknowledges, so the ring's size
  is the send window and the transport keeps no second copy (the native stack's
  `write_external` already lends a span this way). On io_uring the ring is one
  registered region and each slice is a fixed-buffer send.
- Backpressure needs no API: when the ring is full the producer waits for a release.
- `io::send_ring` is a helper beside the concept. `reserve` and `commit` are the
  part of .NET's pipelines that works best (`GetSpan`, `Advance`): serializing
  straight into transport memory.
- Because a zero-copy write may complete only a round trip later, the pattern is to
  issue writes and release on completion, not to await each before producing the
  next.

## How each implementer meets it

| Implementer | `read()` | `write()` | `buffers()` |
|---|---|---|---|
| TCP on io_uring | pops the stream's queue of completed buffer-ring receives; one receive armed per stream | pending writes go as one send per submission, in order; each completes when the kernel has copied it, or at the notification for a zero-copy send from registered memory | the ring's registered pool |
| TCP on epoll | when readable, takes a pool buffer and receives into it | sends at once if the socket takes it, completing inline; otherwise the write waits in the stream's list for writability | the composition's pool |
| TCP on IOCP | a zero-byte receive signals data; then a receive into a pool buffer | overlapped sends of the pending writes, in order; each completes when its send does | the composition's pool |
| TCP on Registered I/O | pops completed pre-posted buffers and posts replacements | deferred sends with one commit per submission; a write from outside the registered region is copied into it and completes at once | the registered region |
| TCP on the native stack | pops in-order receive frames, trimmed | sends segments whose payload is a slice of the caller's memory; a write completes when the peer acknowledges its last byte (small writes may be copied and complete at once) | DMA-capable memory from the stack's pool |
| TLS over any stream | reads from below, opens records in place, returns the same buffer trimmed to plaintext; a record that crosses two buffers is opened piecewise | seals from the caller's bytes into its own ring (memory from the stream below) and writes slices of that ring downward; the caller's write completes once sealed | any memory: the bytes never reach the system |
| QUIC stream | pops reassembled data: parts of decrypted packet buffers, or a copy for small frames so one byte cannot pin a packet | seals ranges of the caller's bytes into packets, again on retransmission; a write completes when its bytes are acknowledged | any memory, as TLS |
| HTTP/2 stream | pops DATA payloads as parts of the connection's buffers; reading extends the flow-control window | the connection's writer frames the caller's bytes and writes header and payload as two writes to the stream below | the lower stream's source |
| Simulator | as the native stack, with faults: late completion, exhaustion, a consumer that stops reading | as the native stack | a plain pool |

The kernel-socket streams become stateful: a bounded receive queue, a waiter, the
head of the pending-write list and the descriptors of the send in flight, in a table
the backend owns, so the handle stays movable.

An HTTP client is one template over `stream`: HTTP/1.1 and HTTP/2 over TCP or TLS,
HTTP/3 over a QUIC stream.

## Through the layers

**Receiving over TLS on the native stack.** The device's frame is trimmed by each
layer, decrypted where it lies, and is the buffer the application's `read()` returns.
One buffer from the wire to the application: no copy, no allocation in any layer.

**Sending without TLS on the native stack.** TCP builds each segment's headers in a
small buffer of its own and the device sends them with a slice of the application's
ring as the payload (a two-part descriptor chain on virtio). The application's bytes
are never copied, and its write completes when the peer acknowledges them.

**Sending over TLS.** Sealing is the one pass over the data that cannot be avoided,
and it is the only one. TLS seals from the application's slice into a ring of its
own and writes slices of that ring to the stream below: the same pattern one layer
down. The application's write completes as soon as its bytes are sealed. Because
lent bytes are immutable, TLS does not seal in place; that costs a second cache
footprint during the pass and no extra pass.

## A socket into a file

The owner asked whether a socket's buffers and a file's are compatible. They are in
type and in registration; not automatically in alignment, and that decides the path.

- **Same type, one region.** A received buffer is a lease and a file write lends a
  span, so bytes `read()` returned can be passed to a file write as they are. No
  system has a buffer type of its own ([05-buffers.md](05-buffers.md)), so one
  region can be registered for both uses.
- **A file through the page cache** (a byte-granular file contract, which GAP-30
  lists as missing): take each buffer from `read()`, lend its bytes to
  `file.write_at(offset, bytes)`, drop the buffer when that write completes. Any
  address and length work, and several writes can be outstanding at different
  offsets. No copy in user space.
- **Direct I/O or a block device** (`O_DIRECT`, unbuffered Windows files, NVMe on
  the native stack) needs whole blocks at an aligned address. Received data has
  neither property. Here the file side owns the memory: block-aligned buffers from
  the device's `buffers()`, filled with `read_into` until a whole number of blocks
  is there, then written. The kernel's copy from the socket is the one copy that
  cannot be avoided on a kernel socket; nothing is added to it. Over TLS,
  `read_into` opens records directly into the destination. The last partial block
  is the filesystem's to pad or hold.

**Registered I/O into a Windows I/O ring** (the owner's specific case). From memory
of both interfaces, to be proven on the Windows VM before anything is built on it:

- both register ordinary virtual memory: Registered I/O returns a buffer id for a
  region, an I/O ring a table index. One region can be registered with both, and
  bytes received at (buffer id, offset) are written as (table index, the same
  offset) with no copy. The pool keeps both names per region;
- an I/O ring also accepts a plain pointer, so the second registration is optional
  and only saves the per-operation page locking;
- Registered I/O is the friendlier side: the application chooses where each receive
  lands, so a file-bound connection can post receives into the next free bytes of a
  block-aligned buffer, and data accumulates contiguous and aligned;
- the probe to run: one region registered with both, a receive into it, an I/O ring
  write from it by registered reference and by pointer, buffered and unbuffered; and
  which Windows versions have the I/O ring write operation at all.

Not designed here: moving bytes from a socket to a file inside the kernel
(`splice`), which avoids user memory entirely but bypasses TLS and every other
layer.

## Optional capabilities and helpers

Capabilities, as concepts a stream may also model, each with a fallback helper:

- **`read_into(span)`**: receive into memory the caller chose (a file's cache page,
  an aligned block buffer). The span is lent like a write's bytes, and the await
  returns the count. This is not a rare case: it is the right call whenever the
  destination has requirements of its own, and every kernel-socket, native and TLS
  stream should have it natively.
- **`abort(code)`**: QUIC and HTTP/2 streams; a reset on TCP.
- **`drained()`**: completes when everything written has left (sent, or
  acknowledged where the transport knows). For a graceful close.

Helpers in `async-io`, over any `stream`:

- `io::reader`, the contiguous window that parsers sit on
  ([07-parsing.md](07-parsing.md));
- `io::send_ring`, above;
- `io::acquire` and `io::acquire_region`, which wait for memory from a source;
- `io::any_stream`, type erasure in its own target, for code that would trade an
  indirect call for one instantiation;
- adapters to and from `byte_stream`, so libraries can move one at a time.

## Compared with the alternatives

| | Caller brings the buffer (today) | Fill and consume: a view of buffered bytes (.NET's pipelines) | Returned buffers, one operation per call (Seastar; decision 0053) | This proposal |
|---|---|---|---|---|
| Kernel-chosen receive buffers | no | yes | yes | yes |
| Idle connection pins a buffer | yes | no | no | no |
| Received data kept without a copy | no | no: a view dies at the next call | yes | yes |
| Send side | three calls | writer memory from the stream, then flush | owned write, waits for completion | one call that lends the caller's bytes; many outstanding |
| Timed-out read | cancels a kernel operation; can lose data | safe | cancels a kernel operation | local; nothing lost |
| Contiguous parsing | natural (appends) | natural | consumer's problem | the reader's window |
| State per stream | none | buffers and cursors | none | a receive queue and a pending-write list |
| Fits Registered I/O | by copying | yes | yes | yes |

Fill-and-consume is the strongest alternative. It loses as the contract because a
view dies at the next call: a layer that must keep bytes has to copy them, and
ownership cannot move down a stack. Its good parts are kept as helpers
(`io::reader`, `io::send_ring`).

## What it costs

- **It replaces a declared contract.** `http`, `uring`, `netstack` and `simulation`
  are preview libraries with milestones declared on `byte_stream`. The stream
  contract suite and every stream implementation change; the adapters make it
  incremental.
- **State per stream** on the kernel-socket backends: on the order of a couple of
  hundred bytes per connection that is not there today.
- **Lent bytes change a project rule.** CLAUDE.md says "the in-flight operation, not
  the caller's coroutine frame, owns I/O buffers". If the record is accepted the
  rule becomes: received buffers are owned leases; written bytes are lent until
  completion. It is reworded in the commit that accepts the record.
- **Shutdown must cancel and await**, since abandoning an operation panics.
- **The consumer no longer chooses receive buffer sizes.** A small message arrives
  in a whole buffer; incremental buffer rings and the reader's refill policies
  ([07-parsing.md](07-parsing.md)) answer that.
- **TLS and QUIC cannot seal in place** on the send side.
- **A zero-copy write can wait a round trip** for its completion.
- **Code size**: a client instantiated for TCP and for TLS is two instantiations;
  `io::any_stream` is the opt-out.

## What the owner decided, and what is still proposal

Decided by the owner on 2026-12-11:

- writes lend the caller's bytes; completion means reusable; many may be
  outstanding; slices of a large buffer are written without ceremony;
- a write is issued at the call, not at the await;
- abandoning any I/O operation is a usage error;
- a stream supports one read at a time; datagram sockets and block devices support
  concurrent reads;
- `read_into` takes a lent span.

Still proposal, to be judged on the prototype: the read half (the stream supplies
the buffer and gives it away), the stateful kernel-socket streams, and the record as
a whole.
