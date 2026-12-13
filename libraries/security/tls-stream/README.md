# tls-stream

Status: experimental (0.1.0).

TLS 1.3 over any `io::byte_stream`, as an `io::byte_stream`: the `tls` library's client or
server (sans-I/O) driven over a transport (uring TCP, native-stack TCP, a simulated
stream), so a protocol written against the stream concept runs over TLS unchanged. HTTPS
is the `http` library over it (`examples/https`). Not reviewed for production use
(decision 0045). Decision 0047 amendment 2 records the design.

## API

`vtr/tls_stream/stream.hpp`, whose file comment states the buffers, the write options
and what each read result means: `stream_state<Conn, Inner, Frames>` owns the transport
and runs the handshake; `stream<Conn, Inner, Frames>` is the `io::byte_stream` handle to
it.

- Writes coalesce into one record while the transport is busy; `flush` and
  `flush_and_shutdown_write` (decision 0027) carry through to the transport, with
  close_notify in the same transport write as the last record.
- A transport EOF without close_notify is a truncation (`connection_reset`).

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

- `tls_stream_test`: the byte_stream contract suite, every case, between a TLS client
  and server over ideal and partial-write transports; then flush, shutdown and
  close_notify, coalescing, truncation, failed handshakes with their alerts, small
  leases and KeyUpdate.
- `https`, `https_sim`, `https_interop` (`examples/https`): the HTTP server and client
  over it on io_uring and the simulated native stack, and against curl and
  `openssl s_server`.

Per-test evidence is in `tests/README.md`, with the mutations run so far (not in the
tree as `tests/mutations.json` specs) and the equivalent mutant.

## Benchmarks

`tls_stream_bench`. No numbers are recorded yet; they go in this section, with the
machine and its load.
