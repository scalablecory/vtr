# 0027: Write options (flush, shutdown) in the stream contract

- Status: accepted (by the owner, 2026-12-08)
- Date: 2026-12-08
- Phase: 7
- Governs: `hal/linux/uring/`, `hal/windows/iocp/`, `libraries/io/async-io/`,
  `libraries/io/simulation/`, `libraries/net/http/`, `libraries/net/netstack/`,
  `libraries/net/tcp/`, `libraries/security/tls-stream/`

## Context
`io::byte_stream` (`libraries/io/async-io/include/vtr/io/concepts.hpp`) has `write(lease,
token)` and a separate synchronous `shutdown_write()`. Phase 7 asks for write options in
the contract: none, `flush` and `flush_and_shutdown_write`, so a layer that buffers (HTTP
now, TLS in phase 10, QUIC in 11) can pass "send this now" and "this is the last data"
down the stack, and the final data and the shutdown leave together (for TCP, the FIN on
the last segment). The HTTP buffering work in this phase depends on it.

Today a server response ends with `write` (or `write_owned`) then `shutdown_write()`; on
the native stack the FIN goes in its own segment when the data was already sent, and
`uring` issues the shutdown as a separate system call after the send completes.

## Alternatives
- A. An options argument on the existing operations: `write(lease, token, opts)` and
  `write_owned(lease, token, opts)` with `opts` an enum (`none`, `flush`,
  `flush_and_shutdown_write`), defaulting to `none`. Backends without buffering treat
  `flush` as `none`; `flush_and_shutdown_write` is write-then-shutdown done by the
  backend (TCP: FIN set on the last segment; uring: a `shutdown` SQE linked after the
  send). `shutdown_write()` stays for a shutdown with no data.
- B. Separate operations: `flush(token)` and `write_and_shutdown(lease, token)`. More
  names in every backend and every adapter, and a buffering layer still has to decide
  which to call per write.
- C. A stream-level mode set before writing (`set_auto_flush`). State on the stream and a
  call that changes the next write's meaning: easy to misuse across coroutines.

## Decision
A.

- `enum class io::write_option : std::uint8_t { none, flush, flush_and_shutdown_write };`
- `byte_stream` requires `write(lease, token, write_option)` and `owned_write_stream`
  requires `write_owned(lease, token, write_option)`. The two-argument forms remain (as
  the same functions with a defaulted parameter), so callers that pass nothing are
  unchanged.
- Meaning:
  - `none`: the stream may hold the bytes (a buffering layer, or TCP's Nagle when it is on).
  - `flush`: everything written so far is passed downstream now, and the downstream is
    flushed in turn. Completion still means "accepted", not "acknowledged".
  - `flush_and_shutdown_write`: `flush`, then no more writes; the peer reads EOF after
    this data. Once it completes successfully, later writes fail with
    `error::invalid_argument`; on error the shutdown did not happen.
- Backends: the native TCP stream sets FIN on the segment carrying the last byte when it
  fits the window (else on the next); `uring` links an `IORING_OP_SHUTDOWN` after the
  send (`IOSQE_IO_LINK`); the simulator records the option so tests can assert on it. A
  backend without buffering treats `flush` as `none`.
- The stream contract suite gains cases for each option, including the FIN-on-last-segment
  count on the native stack and the linked shutdown's error paths on uring.

## Consequences
- Easier: HTTP's buffered head-plus-body and its last write become one I/O and, for TCP,
  one segment fewer per response; TLS can carry close_notify with the last record.
- Harder: every backend and test double gains a parameter (a mechanical change); a
  linked SQE in uring has its own failure mode (the send short-written: the shutdown is
  canceled, and the completion reports it).
- Pay-for-use: one byte of argument per call; no field, allocation or recurring work.
- Revisit if a protocol needs a write option that is not ordered with data (TCP urgent
  data is out of scope).

## Evidence
- `concepts.hpp` and the HTTP server's response path on 2026-12-08: `shutdown_write()` is
  a separate call after the last write.
