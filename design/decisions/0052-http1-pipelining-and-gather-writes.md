# 0052: HTTP/1.1 pipelining, the shared send path and gather writes

- Status: proposed (decided by Claude under the owner's 2026-12-09 delegation; a record Claude writes stays proposed until the owner accepts it)
- Date: 2026-12-11
- Phase: 11
- Governs: `libraries/core/sync/`, `libraries/io/async-io/`, `libraries/net/http/`

## Context
Phase 11's section "HTTP/1.1 pipelining and the shared send path" adopts the owner's
note on client pipelining (`~/Documents/Research To Follow Up On/HTTP Pipelining.md`):
several requests in flight on one connection, waiter-driven batching with no timer,
double buffering with one send outstanding, a flush reservation, byte-position
watermarks, `Expect: 100-continue`, early final responses, and optional per-request
timing chosen at compile time. HTTP/2's client is to reuse the request API and timing.

`http::client` (`libraries/net/http/include/vtr/http/client.hpp`) serves one request at
a time and one owner. Gather writes (`io::gather_write_stream`, `io::write_all_gather`,
`vtr/io/gather.hpp`) landed in phase 9 (commit 55b22f2b) without a record: uring sends
the table with one `IORING_OP_SENDMSG`, the native TCP stream copies the ranges into its
send ring in one call, the simulator flattens them into one write, and the stream
contract suite (`gather_sends`) runs on all three. They extend decision 0027's contract.

Constraints: `http` must not depend on the executor (check-deps forbids it), so the
coroutine wait lists of `sync` (decision 0016) cannot be named by `http`; connections
are core-affine (decision 0029); pay-for-use (a sequential client carries nothing of
this); no ordinary mutex across `co_await`.

## Alternatives
Gather writes:
- **A. A refinement concept `gather_write_stream` beside `byte_stream`**, the table in
  a lease the write owns (so it outlives the caller's frame until terminal completion),
  at most eight ranges, each copied into the lease or borrowed; `write_all_gather` sends
  a table on any stream (range by range where the stream has no `write_gather`). A
  stream without it pays nothing; a caller gets one send where the stream can.
- B. `write(span<lease>)` in `byte_stream` itself: every stream (and every test double)
  must implement it, and a borrowed range needs a lease per range.
- C. Copy framing and body into one buffer: a copy of the body per chunk, which is what
  borrowed writes exist to avoid.

The shared connection's waiting:
- **A. The client is generic over a wait queue** (`http::wait_queue`, a concept that
  `sync::wait_list` satisfies: intrusive waiters in the awaiting frames, FIFO, a
  cancel token that unlinks a waiter at once, wakeups posted by the composition's
  executor, never resumed inline). `http` names no executor; the composition passes
  `sync::wait_list` (or any type with its shape).
- B. `http` depends on `sync`: breaks the rule that `http` needs no executor.
- C. A wait list inside `http` that resumes waiters inline: a release from inside a
  completion would resume another writer on the releasing coroutine's stack, the
  reentrancy `sync` was built to avoid.

The sequential client:
- **A. `http::client` stays a separate, smaller type**; the pipelined one is
  `http::pipelined_client` in `vtr/http/pipeline.hpp`. They share the request-head
  formatting and chunk framing (`detail/request_head.hpp`). A sequential composition's
  client keeps its size and symbols (checked by `sizeof` in `http_pipeline_test` and the
  footprint gate of `http_hello`, which names no pipeline symbol).
- B. `http::client` becomes the sequential scheduler of the pipelined engine
  (`MaxOutstanding = 1`): one implementation, but the sequential client would carry the
  slot ring, the wait queues, the position counters and the reservation, which is what
  pay-for-use forbids, or `if constexpr` around each, which is two implementations in
  one file.

Who drives a send (the note has a send pump; `http` cannot spawn one):
- **A. The coroutine that needs bytes on the wire drives the send** and awaits it: a
  `finish()` that submits, a `flush()`, `wait_for_sent()`, a body write that does not
  fit, and `receive()` for a request whose bytes are still buffered. At most one send is
  outstanding; whoever finds one in flight waits for its completion (a wait on the
  progress queue) and then sends what is buffered, its own bytes and any others'.
  Send ownership is released before the submission is awaited, so the next writer
  serializes into the other buffer while the first is in flight.
- B. A detached sender coroutine per connection: needs a spawner (an executor or scope)
  in `http`, a frame per connection, and a lifetime longer than any request.
- C. `finish()` never awaits the transport (the note's working assumption): then some
  other coroutine must await the write, which is B.

## Decision
Gather writes: A, as landed in phase 9, recorded here as an extension of 0027. The
option applies once the whole table has been taken. First users: the server's and both
clients' chunked borrowed writes (size line, bytes and CR LF in one send), the request
head with a borrowed body, and a buffered prefix with large caller content (the note's
"does not fit" case: the buffered bytes and the caller's are one ordered gather). TLS
(phase 10) frames a table into records without joining it first, when its stream
adapter exists.

`http::pipelined_client<Stream, Timers, Waits, MaxOutstanding = 8, Clock = void,
Frames>`:
- **1. Send ownership.** `begin()` waits in a FIFO (`Waits`) for send ownership, a free slot
  of the `MaxOutstanding` ring and eligibility; the grant is a handoff to the oldest
  waiter, and a granted waiter destroyed before it runs passes the grant on (as
  `sync::semaphore` does). The owner holds it for its whole message, including body
  writes, until `finish()` or the request's destruction.
- **2. Batching.** At `finish()`: the message's framing is completed and its end position
  published; if the buffer has reached `batch_target`, or a flush reservation is held,
  or `handoff_budget` consecutive handoffs have happened, or no eligible writer waits,
  the bytes are submitted; otherwise ownership passes to the next writer and nothing is
  sent. `flush()` always submits. A writer whose grant is taken back (abandoned) leaves
  its predecessors' bytes buffered: whoever then awaits them (`receive()`,
  `wait_for_sent()`, `flush()`, the next `finish()`) sends them, so no awaited byte is
  stranded.
- **3. Buffers.** Two: the writable lease and the one in flight (owned by the sending
  coroutine until the stream completes or releases it; with `write_owned` the stream
  returns it to the pool on acknowledgement). Both busy: the writer waits for the send's
  completion. No chain of buffers; header growth uses the writable buffer within
  `max_request_head`.
- **4. Positions.** `serialized`, `submitted` and `completed` over the plaintext stream;
  each request records its begin and end. A partial write advances `completed` by what
  it confirmed. `flush()` waits for its call's serialized position, `wait_for_sent()`
  for the request's end.
- **5. Flush reservation.** `wait_for_flush_ready()` (owner only) waits until no send is in
  flight, then reserves the next submission: no other coroutine submits while it is
  held, and the batching never consumes it. The owner's next `flush()` or `finish()`
  submits at once and releases it; so do cancellation of the wait and destruction of the
  request. It promises a local send can start, not transmission.
- **6. Receive order.** The slot ring is the receive cursor: a request's `receive()` waits
  until its slot is the oldest. A response read to its end, or an abandoned request's
  response drained by the next receiver (within `max_drain` bytes and `drain_timeout`,
  else the connection is retired), advances it. Bytes after a response stay buffered for
  the next one.
- **7. Eligibility.** At most `MaxOutstanding` requests outstanding; no request begins
  after a non-idempotent one (RFC 9110 9.2.2) until its final status has arrived. The
  client retries nothing: it cannot reconnect, and RFC 9112 9.3.1 forbids retrying a
  non-idempotent request automatically. `retry_safe()` says whether a failed request may
  be retried on a new connection (idempotent, or none of its bytes was submitted).
- **8. Failure.** `Connection: close`, EOF, an Upgrade (101), a malformed response or a
  failed write retires the connection: every waiter (writers, receivers, the progress
  queue) is woken and returns an error. A failed write does not show the server did not
  process the request.
- **9. `Expect: 100-continue`.** `begin(..., expect_continue)` adds the field;
  `wait_continue()` sends the head alone and waits for 100 or a final response, at most
  `continue_timeout` (then the body is sent anyway, RFC 9110 10.1.1). A final response
  that arrives while the body is being sent (seen by a `receive()` on another coroutine,
  or by `wait_continue()`) stops the upload: further writes fail; `finish()` ends a
  chunked body with its last chunk (the connection stays usable if the response allows),
  and a length-framed body that cannot be completed retires the connection after the
  response.
- **10. Timing.** `Clock = void` reads no clock and stores nothing (`[[no_unique_address]]`
  storage and `if constexpr`; the `sizeof` check in the tests proves the slot is the
  same size on gcc and clang). With a `time::clock`, each request gets the note's
  twelve boundaries. One clock reading per send stamps every request the send covers;
  a partial completion stamps only the requests whose bytes it confirmed. The time the
  parser first attributes a response byte is `first_response_byte`, labelled as
  observation, not arrival.

The server batches by the same rule: a buffered handler's response whose next request
is already complete in the connection buffer (head parsed, no body) is held and leaves
with the next response, coalesced into the response buffer up to its size; every other
send (errors, 100 Continue, streamed responses) first sends what is held.

## Consequences
- Two client types to maintain; the shared head and framing code keeps their wire
  output identical.
- Finishing a request can wait for one send's completion (backpressure); the note's
  "finish never awaits" is not met, by alternative C's cost.
- Compositions pass a wait queue type (`sync::wait_list`): one more template argument.
- The HTTP/2 client keeps its own `exchange` until it is rebuilt on this request API
  (its stream multiplexing does not use the in-order receive cursor); a phase-11 item.
- Revisit buffering (ring or pooled buffers) only if measurements show double buffering
  falls short; the benchmark has the three configurations.

## Evidence
- Phase 9 commit 55b22f2b: gather writes, the contract suite's `gather_sends` on uring,
  the native stack and the simulator; one write instead of three for a borrowed chunk.
- `http_pipeline_test` (this phase): the note's validation list over a scripted stream.
