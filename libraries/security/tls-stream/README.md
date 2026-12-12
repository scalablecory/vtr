# tls-stream

Status: experimental (0.1.0).

TLS 1.3 over any `io::byte_stream`, as an `io::byte_stream`: the `tls` library's client or
server (sans-I/O) driven over a transport (uring TCP, native-stack TCP, a simulated
stream), so a protocol written against the stream concept runs over TLS unchanged. HTTPS
is the `http` library over it (`examples/https`). Not reviewed for production use
(decision 0045). Decision 0047 amendment 2 records the design.

## API

- `vtr/tls_stream/stream.hpp`:
  - `stream_state<Conn, Inner, Frames>`: owns the transport (`Inner`), refers to a
    `tls::client` or `tls::server` (`Conn`) and to three caller buffers
    (`stream_buffers`: `in`, at least `max_record`; `out`, at least `min_out` and the
    largest flight; `plain`, any size). `handshake(token)` runs the handshake (a client
    sends its ClientHello first); `handle()` gives a `stream`; `update_key(ask_peer)`
    sends a KeyUpdate; `failure()` and `peer_failed()` name the alert that ended the
    connection; `quiesce()` completes when nothing is being sent; `close()`.
  - `stream<Conn, Inner, Frames>`: the `io::byte_stream` (`read`, `write` with the
    decision 0027 options, `shutdown_write`, `close`), a movable handle to the state.
  - `stream_connection`: what the adapter needs of a connection (both sides have it).
- Write options: `flush` completes once everything written has been sealed and accepted
  by the transport (whose last write carries `flush`); `flush_and_shutdown_write` and
  `shutdown_write()` send close_notify (RFC 8446 6.1) in the transport write that carries
  the last record, with the transport's `flush_and_shutdown_write` (TCP: the FIN rides
  with it). A write with no option leaves at once when the transport is idle; writes made
  while it is busy are coalesced into one record (Nagle's rule, per record).
- Reads: application data, as much as the lease's room takes; 0 at the peer's
  close_notify; a transport EOF without close_notify is connection_reset (a truncation);
  a failed connection gives connection_aborted (our alert) or connection_reset (the
  peer's). A KeyUpdate request read is answered.

Example: `examples/stream_example.cpp` (a client and a server over a simulated stream
pair: handshake, a line each way, close_notify each way with the last record).
Composition: `examples/https` (HTTPS on io_uring and its simulated twin on the native
stack; curl and OpenSSL interop).

Untrusted input: TLS records from the transport, parsed by `tls` (`tls_connection_fuzz`, `tls_record_fuzz`); the adapter frames nothing itself.

Footprint gate: `tls-stream_footprint`, `https_footprint_plaintext`

The first checks what the example links against its dependencies; the second that the
plaintext HTTP client and server (`hosted_http_client`) link no TLS: no state machine,
record layer, adapter or X.509 code, so no TLS per-connection state either.

## Ownership, cancellation, allocation

No heap. The caller owns the connection, its configuration and the buffers, and they
outlive the state; the state owns the transport. Stream handles refer to the state (a
handle that goes closes it). One sender, the pump, is a task started when there is
something to send; it refers to the state until its transport write completes, so after
`close()` the caller awaits `quiesce()` before the state goes (the destructor panics
otherwise). Received records are opened in place in `in` and copied into the read's
lease; nothing is borrowed across a call.

Cancellation: a read's token cancels its transport read (the stream stays usable, as the
contract requires). A write's token, while the write waits for the transport, cancels the
pump's transport write: part of a record may have gone, so the output ends (later writes
fail with `canceled`). The handshake takes a token (a deadline is the caller's: the HTTPS
example's is 10 s). A read or handshake waiting for room in `out` (the transport has not
taken what the connection must send first: a flight, or the answers to a peer's
KeyUpdates while that peer does not read) observes its token in the same way: the
pump's transport write is canceled, the operation completes with `canceled`, and the
output ends; a failed handshake waiting for its alert to go out ends the wait and returns
the failure. So a peer that floods KeyUpdate requests and never reads holds a connection
only until the caller's timeout (`tls_stream_test`, "a read waiting for room in `out`
observes its cancel token").

Frames: the state's coroutines take their frames from `Frames` (decision 0040, the
default pool by default); each pump start also takes a starter frame from the default
pool.

## Limits

- One read and one write in flight at a time (the byte_stream contract).
- `out` must hold the largest flight the connection writes in one step (the server's
  first: its chain plus about 400 bytes; `2 * max_record` holds a 16 KiB chain); a read
  keeps `reserve` (128) bytes of it for what it must answer.
- A write waits while `plain` is full; the pump seals `plain` into records as room in
  `out` allows.

## Known hazards

- **A transport read abandoned** (its read's awaiter destroyed while waiting, not
  canceled) may still write into `in`: later reads fail with `io_failure`, and the
  buffers must outlive the transport's completion as the async-io rules require.
- **close() without a shutdown is an abort**: the peer sees the transport end without
  close_notify. The HTTP server always shuts down first.
- **Not independently reviewed** (decision 0045).

## Not supported

Owned and gather writes (`write_owned`, `write_gather`: the stream copies into `plain`,
and `io::send_owned`/`io::write_all_gather` fall back to `write`); 0-RTT; a lazy handshake
inside the first read or write (the composition runs `handshake()` and bounds it).

## Verification

- `tls_stream_test`: the byte_stream contract suite (`vtr/io/testing/stream_contract.hpp`,
  every case) between a TLS client and server over simulated streams, ideal and over a
  transport that splits writes into 700-byte chunks and accepts 30% of writes partly;
  then flush reaching the transport, a flush write completing only once a busy
  transport has taken it, close_notify with the last record and the FIN in one
  transport write, a shutdown write larger than `out` sent whole before the FIN,
  coalescing while the transport is busy (a gated transport), a truncation, a failed
  handshake on both sides with its alert (also over partial writes, and with the
  transport busy when the alert is written), a record read through a small lease, the
  states before the handshake and after close, and a KeyUpdate request answered by the
  reading side.
- Mutations (`tools/mutate.py`, 14; 13 killed): the flush option, the FIN with the last
  record, close_notify, the last-write rule, a flush write waiting for the transport,
  one pump (coalescing), truncation as connection_reset, the alert finished after a
  failure, the peer's alert told from ours, the KeyUpdate answer sent from a read.
  Survivor, equivalent: the rule that a handshake flight waits for `out` to empty (a
  peer answers a flight only after receiving all of it, so `out` is already empty).
  Specs: `build/tls_stream_mutations*.json`.
- `https`, `https_sim`, `https_interop` (`examples/https`): the HTTP server and client
  over it on io_uring and on the native stack in the simulator (with loss, duplication
  and reordering), curl against the server and the client against `openssl s_server`.
- Benchmark `tls_stream_bench`: not yet measured (the development machine is shared).
