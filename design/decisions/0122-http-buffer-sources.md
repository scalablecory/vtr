# 0122: The HTTP server waits for its buffers

- Status: auto-accepted (decided by Claude under the active M5 delegation)
- Date: 2026-12-21
- Phase: 11b
- Governs: `libraries/net/http/`, `platforms/web-host/`, `plan/phase-11b-io-model.md`,
  `plan/adhoc/m5-http-source-cost.md`

## Context

A connection that finds a buffer pool empty answers 503 or fails its write at once.
Decision 0120's sources let a stream wait for a buffer to come back, and decision 0121
carries them through the kernel's and the simulator's streams, but the HTTP server takes
`buffer_pool&` and never waits. Waiting needs a policy: how long, what else the time
covers, and what a failing source means. A server that does not wait must not pay for it
(strict pay-for-use).

## Decision

- **1. The stream carries the capability.** `http::http_sources` names three members of a
  stream: the request source, the response source and the connection's `source_state`.
  `http::connection` keeps its four template parameters and its fields; every use is
  behind `if constexpr`. A stream with only part of the capability does not compile.
  `source_stream` and `source_listener` add it to any stream and listener, and
  `serve_sources` and `serve_connection_sources` take the pools from the sources. A pool
  passed beside a source that is not its provider panics by name.
- **2. The start.** The wait for the request buffer and the wait for the first byte share
  one absolute `idle_timeout` from the connection's start. It is used once; later requests
  have the ordinary idle time. The stream is not read while no buffer is held, so a peer
  that closes is noticed only when the wait ends.
- **3. Responses.** A buffered or awaited response has one absolute `write_timeout` across
  the wait for its buffer, the handler and the sends; an awaited handler's stop includes
  it. Each write, flush and finish of a streaming handler has one across all its waits and
  sends. Nothing starts afresh when a buffer arrives. A synchronous handler cannot be
  interrupted: its response is dropped before the send when the time is up. A pulling
  handler's body reads are inside its response's time, as the handler is.
  A pipelined response held for the next one (decision 0052) was finished in its own time,
  and the next one's deadline does not decide its fate. It joins the next one's send only
  while that has its whole `write_timeout`, within a millisecond (responses made back to
  back); otherwise it leaves first in a send of its own, with a `write_timeout` from there.
  The next one's deadline is not moved for it. A response past its deadline is never held:
  the deadline of the one after it would let it out late.
- **4. Late buffers.** The deadline and the server's stop are checked again when a buffer
  arrives; past either it goes straight back. Bytes the transport already accepted keep
  their own completion.
- **5. Ends.** A wait that runs out, or is stopped, closes the connection without a
  response. Running out is counted in `server_stats::timeouts`.
- **6. A failing source.** `out_of_space` and `io_failure` thrown by a source are a
  refusal, as an empty pool is without sources: 503 where a buffer for it can be had in
  one try, a failed write when streaming, counted in `server_stats::no_buffer`, which with
  sources counts nothing else. Any other exception leaves the connection: a contract
  violation stays a panic.
- **7. What never waits.** Detaching a request, error responses, 100 Continue, the 503
  over the connection limit and the closing linger try the provider once. A pipelined
  response held back is sent before its connection waits, under item 3's time of its own,
  so no connection waits for its own buffer; when that send fails, nothing follows it.

## Consequences

- The sources, their pools, signals and queues outlive the listener, every connection and
  every buffer a handler detached, on one core.
- A handler that keeps leases of the response source while it writes can make its own
  write wait; the write's deadline bounds that.
- The web application and the images still refuse at once. Their roots are the next unit
  (`plan/phase-11b-io-model.md`).

## Alternatives

- **A policy parameter on `connection`, or a run-time flag.** The first renames every
  ordinary instantiation and the second adds a field and a branch to it; the capability on
  the stream does neither.
- **A deadline of its own for each wait.** A connection could then hold its request buffer
  for the wait, the handler and the send in turn, three times what the configuration says.
- **503 when a wait runs out.** It needs the buffer that could not be had, and the peer
  has waited its time already.

## Evidence

[The cost and test report](../../plan/adhoc/m5-http-source-cost.md): the ordinary server's
sections, symbols and coroutine frames against the base, and the tests over simulated
streams, the native stack and io_uring.
