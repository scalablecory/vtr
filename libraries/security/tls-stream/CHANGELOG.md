# Changelog: tls-stream

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decisions 0045, 0047 amendment 2). TLS
  1.3 over any `io::byte_stream`, itself a byte stream: `stream_state` (the transport,
  the connection, three caller buffers) and `stream` handles; the handshake under the
  caller's token; write options through TLS (flush; close_notify with the last record and
  the transport's shutdown); coalescing while the transport is busy; truncation reported
  as connection_reset; KeyUpdate answered while reading. Passes the stream contract suite
  over simulated streams. Known hazards: a transport read abandoned, close() without a
  shutdown is an abort, not independently reviewed.
- A read or handshake waiting for room in `out`, and a failed handshake waiting for its
  alert to go out, observe their cancel token (review P10T-1): the pump's transport
  write is canceled and the operation completes.
- Converted to decision 0096: the transport is a converted byte stream, whose failures
  are caught at one boundary; read, write, `shutdown_write()` and `update_key()` throw
  (an alert as `tls::raise_alert`'s kind with the alert as the detail, a truncation as
  `connection_failure`, misuse as `state_conflict` or `invalid_argument`); cancellation
  stays a value; `handshake()` returns `bool` and throws its failures; `update_key()`
  returns `bool`; a write after the shutdown throws `state_conflict` (`closed`), not
  `invalid_argument`. `abort()` is forwarded to the transport (no close_notify), so the
  stream is an `io::abortable_stream` when its transport is. The header's bodies moved
  to `detail/stream_state.hpp`.
- `stream::peer_endpoint()` gives the transport's, when the transport has one, so an HTTP
  server over TLS names its peer (`http::peer_stream`).
- `tls_stream_bench` measures the record path of a server over
  `tls::with_quic_option<P>` against one over `P` (decision 0217), receiving and writing,
  at 16 KiB and 256 bytes; the earlier 16 KiB case is its "server receives 16 KiB, P".
