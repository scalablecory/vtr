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
