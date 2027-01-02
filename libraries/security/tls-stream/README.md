# tls-stream

Status: experimental (0.1.0).

Names: target `vtr::tls-stream`, include `<vtr/tls_stream/...>`, namespace `vtr::tls`.

TLS 1.3 over any converted `io::byte_stream` (decision 0096: its failures throw), as a
converted `io::byte_stream`: the `tls` library's client or server (sans-I/O) driven over a
transport (uring TCP, native-stack TCP, a simulated stream), so a protocol written
against the stream concept runs over TLS unchanged. HTTPS is the `http` library over it
(`examples/https`), through `io::legacy_stream` until http converts. Not reviewed for
production use (decision 0045). Decision 0047 amendment 2 records the design.
[USAGE.md](USAGE.md) shows it in use.

`vtr/tls_stream/stream.hpp`, whose file comment states the buffers, the write modes and
what each read result means: `stream_state<Conn, Inner, Frames, Hook>` owns the transport
and runs the handshake; `stream<Conn, Inner, Frames, Hook>` is the `io::byte_stream`
handle to it, an `io::abortable_stream` when the transport is one, and with
`peer_endpoint()` (the transport's) when the transport has it. `Hook`, `no_pump_hook` by
default (no byte, call or branch), is the pump's hook (`pump_hook`): told each seal of
written plaintext with where its records end in `out`, and each transport write's bytes
taken, so an observer can say when a written byte is in the transport (an event log ending
a request when its response's last record is on the wire) without changing what is sent.
A hook that also has `reading(const read_wait&)` (`read_wait_hook`) is told before each
transport read what it waits for: the peer's flight during the handshake, the rest of a
record (with the bytes held and, once the header is in, the record's length), or the next
record (decision 0244 amendment A4). A hook without it costs nothing for the reads.

- What is written with `io::more` waits here, for as long as it takes, for the write that
  completes it: both leave as one record. A full `plain` is sealed all the same.
- A write without `io::more` is sealed at once and passed to the transport; writes made
  while the transport is busy leave as one record.
- `io::flush` reaches the transport also when nothing waits here, and `io::end` carries
  through to it, with close_notify in the same transport write as the last record.
- A transport EOF without close_notify is a truncation (`connection_failure`,
  `connection_reset`).
- A connection that fails with an alert throws the alert's kind, the alert as its detail.
- `abort()` aborts the transport (a TCP reset): no close_notify, no alert.

Examples, the guide's: `examples/tls_first.cpp` (a client over io_uring TCP against
OpenSSL servers that answer, have the wrong name or authority, speak no TLS, hang up or
are not there, driven by `tls_peers.py`), `stream_example.cpp` (a client and a server
over a simulated stream pair: handshake, a line each way, close_notify each way with the
last record).
Composition: `examples/https` (HTTPS on io_uring and its simulated twin on the native
stack; curl and OpenSSL interop).

Untrusted input: TLS records from the transport, parsed by `tls` (`tls_connection_fuzz`, `tls_record_fuzz`); the adapter frames nothing itself.

Footprint gate: `tls-stream_footprint`, `https_footprint_plaintext`

The first checks what the example links against its dependencies; the second that the
plaintext HTTP client and server (`hosted_http_client`) link no TLS: no state machine,
record layer, adapter or X.509 code, so no TLS per-connection state either.

## Files

- `include/vtr/tls_stream/stream.hpp`: the stream, its state and the pump's hook.
- `include/vtr/tls_stream/received_records.hpp`: `received_records`, the unread text and
  the part of a record that has come, over a transport with the receive contract.
- `include/vtr/tls_stream/detail/receive_op.hpp`: the awaiters of `wait()` and of the
  `read()` made of it (part of `stream.hpp`).
- `include/vtr/tls_stream/input_owner.hpp`: `input_owner`, who owns `in` while the system
  still has a read that nobody waits for.
- `include/vtr/tls_stream/stream_pages.hpp`: `stream_pages`, a connection in one block of
  pages, wiped when it goes.
- `include/vtr/tls_stream/resting_pages.hpp`: `resting_pages`, the same for a server with
  very many connections: the large buffers go back while nobody sends anything.
- `include/vtr/tls_stream/detail/stream_state.hpp`: the state's bodies (part of
  `stream.hpp`).

## Ownership, cancellation, allocation

No heap. The caller owns the connection, its configuration and the buffers, and they
outlive the state; the state owns the transport. Stream handles refer to the state (a
handle that goes closes it). One sender, the pump, is a task started when there is
something to send; it refers to the state until its transport write completes, so after
`close()` the caller awaits `quiesce()` before the state goes (the destructor panics
otherwise).

Over a transport that only has `read(lease)`, received records are opened in place in
`in` and copied into the read's lease; nothing is borrowed across a call. Over one that
gives the receive contract (`vtr/io/receive_stream.hpp`: the simulated streams, the native
TCP, `uring::tcp_receive_stream`, IOCP's and RIO's) the stream gives it too, and `in` may
be empty:

- A record that lies whole in one piece of the transport's is opened there. It keeps that
  buffer until its text is consumed, or until a wait asks for more than it has.
- All else goes into one block of the default pool: the unread text and, behind it, what
  has come of the next record. It grows with what comes, not with what a record's header
  promises: a header and one byte take 64 bytes. From a quarter of a record on the block
  has room for all of it, 16.7 KB for the largest.
- Who waits with nothing holds nothing. So as many peers as the transport has buffers may
  each be silent in the middle of a record, and the next one is still heard.
- `take()` gives the text's own memory away: the transport's buffer, or the block, which
  goes back with the last lease. Text is wiped when its memory goes back.
- At the most a stream holds `most_unread` (64 KiB) of unread text and one record.

The system may have a read of the transport when the state goes: its reader's task was
destroyed while it waited. `in` then has to stay until that read has ended, which an
`input_owner` beside it tells (`stream_buffers::owner`). `stream_pages` does that for a
connection in a block of pages: keys and plaintext are wiped when the connection goes,
`in` when the read has ended, and then the pages go back.

**A stream can rest** when its buffers are in `resting_pages`: 64 KiB of its 72 go back,
wiped, at `rest()`, and the next bytes that come take them again. Whoever reads the stream
decides when it is quiet, ends its read, and calls it; `can_rest()` says before whether
that would cut anything: output that the peer hasn't taken, a record or a handshake
message that has begun, text that nobody has read (memory: decision 0295). What is written
to a stream that rests goes out in records of some 60 bytes; from the next bytes that come
on they are large again. Of the large buffers `in` and `out` are wiped as far as they were
used, so that no page gets memory for it, and the two with text and messages whole; what a
transport read that failed left in `in` stays there, records that nobody has opened. At
the connection's end all is wiped at once but an `in` that the system may still write
into.

Cancellation: a read's token cancels its transport read (the stream stays usable, as the
contract requires). A write's token, while the write waits for the transport, cancels the
pump's transport write: part of a record may have gone, so the output ends (later writes
throw `state_conflict` (`canceled`)). One whose token was requested before it began takes
nothing, and the output goes on. The handshake takes a token (a deadline is the
caller's: the HTTPS example's is 10 s).

A read may have to wait for room in `out`: the transport has not taken what the connection
must send first, such as the answers to a peer's KeyUpdates while that peer does not read.
It reads the transport meanwhile, and a cancellation ends that read: the operation
completes with `canceled`, and the output stays whole. A failure of the transport, or its
end, is told once the records that came before it have been read. When `in` is full, the
transport's input has ended or failed, or an earlier read was abandoned, there is nothing
to read, and then the cancellation cancels the pump's transport write and the output
ends. A handshake that waits for room ends so too; a failed
one that waits for its alert to go out ends the wait and throws the failure. So a peer
that floods KeyUpdate requests and never reads holds a connection only until the caller's
timeout.

Frames: the state's coroutines take their frames from `Frames` (decision 0040, the default
pool by default); each pump start also takes a starter frame from the default pool.
Without memory for one the program ends (decision 0295). A write that waits for the pump
takes no frame for that.

### Errors

Decision 0096. Every operation throws from its awaiter, after its lease went back to its
pool (a borrowed view is not touched after the throw); the values are its outcomes.

| Operation | Values | Throws |
|---|---|---|
| `handshake(token)` | `true`; `false` when its token canceled it | the alert's kind (below); `connection_failure` (`connection_reset`) when the transport ended or the peer's close_notify did; `invalid_argument` the second time; what the transport throws |
| `read` | bytes read; 0 at the peer's close_notify; `canceled` by its own token | the alert's kind; `connection_failure` (`connection_reset`) at a truncation; `state_conflict` (`closed`, `not_connected`, `canceled` when another operation's cancellation ended the output); `invalid_argument` for a lease with no room; `io_failure` after an abandoned transport read; what the transport throws |
| `write` | bytes accepted; `canceled` by its own token | the alert's kind; `state_conflict` (`closed` once closed or after the write side was shut down, `not_connected`, `canceled` as for a read); what the transport throws |
| `shutdown_write()` | none | the alert's kind; `state_conflict` (`closed`, `not_connected`) |
| `update_key(ask)` | `false` when `out` has no room now (wait for the pump, retry) | the alert's kind; `state_conflict` (`closed`, `not_connected`); `invalid_argument` when the connection refuses it |
| `close()`, `abort()`, `quiesce()` | none | nothing (`noexcept`; `quiesce()` awaits) |

- **An alert's kind** (`tls::raise_alert`, `tls/alert.hpp`'s `to_errc`):
  `authentication_failure` (`authentication`) for a refused certificate, signature, MAC,
  PSK or access; `protocol_failure` (`protocol_violation`) for a peer that broke the
  protocol or shares no parameters; `connection_failure` (`connection_aborted`) for
  internal_error. The detail is the alert (`e.is(tls::alert::bad_certificate)`), and the
  same alert gives the same kind on both sides (`peer_failed()` tells them apart). Every
  error alert ends the connection (RFC 8446 6.2), so a peer can cause one per connection,
  as a TCP reset, never one per record: it is not input a peer sends at line rate
  (decision 0096 item 4.3, R3). close_notify is the value 0, not a failure.
- **Guarantees.** After an alert, ours or the peer's, the stream is **broken**: every
  later read, write, `shutdown_write()` and `update_key()` throws the same; our alert
  still goes out after what was queued before it, then nothing (6.2). After a truncation,
  reads are broken (writes go on until the transport refuses them). After a transport
  failure the operation's direction keeps the code: a failed transport write ends the
  output (later writes throw it again); a failed transport read is not remembered (the
  next read asks the transport). Misuse leaves the stream as it was (**strong**).
- **Effects outside the object.** A write's bytes are copied into `plain`; after a throw
  some of the records sealed before it may have gone. An alert we send is queued and
  goes out when the transport takes it.
- **The conversion boundary** (decision 0096 item 17): the transport's operations are
  awaited through `detail::transport_op`, which catches a `vtr::failure` and keeps its
  code; the operation that sees the code throws the kind async-io's `raise_failure` gives
  it (the transport's detail is not kept). The transport's `shutdown_write()` failing in
  the pump is not kept: the stream is then closed or failed, which the next operation
  finds.
- **The destructor and `close()`** do no I/O beyond closing the transport: without a
  prior shutdown the peer sees no close_notify (a truncation). `abort()` closes through
  the transport's `abort()` (a TCP reset): no close_notify and no alert, and what
  `plain` and `out` hold is dropped, so the peer's reads throw rather than end. The HTTP
  server aborts a cut response that only the close would end (decision 0096 item 19),
  through `io::legacy_stream<tls::stream<...>>`, which keeps `abort()`.

## Limits and frames

- One read and one write in flight at a time (the byte_stream contract).
- Frames, measured with `tools/frames/frames.py list` on `tls_first` (GCC 14, the debug
  build, over uring TCP): the pump 368 bytes, a read 240, the handshake 176, a wait for
  the pump 128. Not held by a test.
- `out` must hold the largest flight the connection writes in one step (the server's
  first: its chain plus about 400 bytes; `2 * max_record` holds a 16 KiB chain); a read
  keeps `reserve` (128) bytes of it for what it must answer.
- A write waits while `plain` is full; the pump seals `plain` into records as room in
  `out` allows.

## Known hazards

- **A transport read abandoned** (its read's awaiter destroyed while waiting, not
  canceled; not over a transport with the receive contract) may still write into `in`:
  later reads throw `io_failure`, and without a `stream_buffers::owner` who holds `in` has
  to keep it until the transport has ended the read, which nothing tells.
- **close() without a shutdown ends like an abort**: the peer sees the transport end
  without close_notify. It also drops what the transport hasn't taken yet, which TCP's own
  close would still send: `plain` and `out`, the bytes of a write with `io::write` that
  has returned among them, and the close_notify of a `shutdown_write()` just before. So
  the last thing before `close()` is an awaited write with `io::flush` or `io::end` (of no
  bytes will do): when it returns, nothing is left here. That wait is as long as the peer
  makes it, so give it a token with a limit, as the HTTP servers do.
- **A promise that nobody keeps stands for good.** What was written with `io::more` waits
  without a limit, and the peer with it, until a write without it (of no bytes will do),
  an `io::end` or `shutdown_write()`; `close()` drops it. `held_plaintext()` counts it.
- **A dropped handle closes the connection.** `stream`'s destructor and move-assignment
  call `close()` on the state, so a handle passed by value to a function that returns
  ends the connection, without close_notify. Pass it by reference, or keep one handle.
- **No wait has a limit of its own.** The handshake and each read wait as long as the
  peer makes them unless their token is canceled: a peer that accepts TCP and sends
  nothing holds the connection until the caller's deadline, or for ever without one.
- **Not independently reviewed** (decision 0045).

## Not supported

Owned and gather writes (`write_owned`, `write_gather`: the stream copies into `plain`,
and `io::send_owned`/`io::write_all_gather` fall back to `write`); 0-RTT; a lazy handshake
inside the first read or write (the composition runs `handshake()` and bounds it). From
`tls`: TLS 1.2 and earlier, and client certificates.

## Verification

- `tls_stream_test`: the converted byte_stream contract suite, every case (abort, a
  closed end, misuse included), between a TLS client and server over ideal and
  partial-write transports; then flush, shutdown and close_notify, coalescing,
  truncation, failed handshakes and a later alert with the kinds they throw, a
  transport's thrown failure, misuse, small leases and KeyUpdate; the pump's hook (each
  seal's place, the bytes each write took, over a busy and a partly accepting transport)
  and its reads' waits (the peer's flight, a record's rest and its length, the next
  record, over a transport that splits records). `tls_stream_leases_test` is the same file
  over a transport that only has `read(lease)`.
- `tls_stream_receive_test` (1 case): the receive contract's suite over transports with
  four sizes of pieces and pipes. `tls_stream_endings_test` (8 cases): random records,
  cuts and readers, each end of the input, and over the native stack a hundred silent
  peers and a close with bytes unread, which ends with a FIN and no reset.
  `tls_stream_records_test` (8 cases): what `received_records` holds, and what it wipes.
- `tls_stream_levels_test` (12 cases): what `io::more` holds back from the transport, what
  lets go of it, below TLS too, and what doesn't: a new key, a canceled write.
- `tls_stream_abandoned_test` (2 cases): a stream that goes while the system has a read of
  its transport; what is wiped then, and when its pages go back.
- `tls_stream_resting_test` (13 cases): when a stream gives its large buffers back, and
  what keeps them; the next record of any size in any pieces, a KeyUpdate, what is written
  meanwhile, and its end; that nothing is left in them, nor in the small ones at the end.
- `hello_web_delivery`, `hello_web_events_h2_twin`, `hello_web_events_twin`
  (`examples/hello-web`): the hook's observer, the event log's request ends over TLS, and
  the handshake's and a split record's waits.
- `tls_record_test`: each alert's kind, code, detail and description.
- `https`, `https_sim`, `https_interop` (`examples/https`): the HTTP server and client
  over it on io_uring and the simulated native stack, and against curl and
  `openssl s_server`.

Per-test evidence is in `tests/README.md`; mutations in `tests/mutations.json`.

## Benchmarks

`tls_stream_bench`: the record path of a server over `tls::with_quic_option<P>` against
one over `P` (decision 0217's acceptance condition), the server receiving and writing, at
16 KiB and 256 bytes per write. First numbers (2026-12-23, clang 20.1.2 linux-clang build,
Intel i7-4810MQ pinned to CPU 2, under `tools/perf/lock.py`, median of 9 runs, load 0.73
to 0.86; `--iterations 2000` at 16 KiB, 20000 at 256 B; each run includes one handshake),
in ns/op:

| The server | `P` | `with_quic_option<P>` |
|---|---|---|
| receives 16 KiB | 1,750,603 | 1,748,069 |
| writes 16 KiB | 1,758,116 | 1,741,543 |
| receives 256 B | 40,327 | 40,293 |
| writes 256 B | 40,220 | 40,099 |

The portable AES-128-GCM dominates: about 107 ns a byte at 16 KiB.
