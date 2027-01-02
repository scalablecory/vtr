# Changelog: tls-stream

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: over a transport that gives the receive contract (`vtr/io/receive_stream.hpp`) a
  TLS stream gives it too: `wait()`, `data()`, `consume()` and `take()`. It needs no `in`
  then, holds no buffer while it waits, and neither does the transport. `read()` stays, a
  wait and a copy. Over a transport that only has `read(lease)` nothing changes.
Usage guide unchanged: its programs run over io_uring's stream with `read(lease)`.

- Documented: `close()` drops what the transport hasn't taken, also right behind a
  `shutdown_write()`; an awaited write with `io::flush` or `io::end` before it loses
  nothing. In the header, the README (the hazard "close() without a shutdown ends like an
  abort") and the guide.
- Changed: without memory for a frame the program ends (decision 0295); no operation
  throws `out_of_space` for it.
Usage guide unchanged: it says nothing of memory that runs out.
- New: `resting_pages` and `stream_state::rest()`: a connection whose large buffers go
  back to the system while nobody sends anything, for a server with very many of them. A
  stream with other buffers has no such call and no byte more.
Usage guide unchanged: a server that `web::serve` runs has it, and its programs have one
connection or a few.

- New: `stream_buffers::owner`, an `input_owner` that tells when no read of the transport
  has `in` any more, and `stream_pages`, a connection in a block of pages that goes only
  then. A read whose task was destroyed may still write there. Without an owner nothing
  changes.
Usage guide unchanged: its programs keep their buffers until the loop has ended.

- Fixed: canceling a read cut what was being written, when the read had to answer a
  KeyUpdate behind a large write that the peer had not taken. The output goes on now,
  unless `in` is full, the transport's input has ended or failed, or an earlier read was
  abandoned. A failure or an end of the transport meanwhile is told behind the records
  that had come before it.
Usage guide unchanged: no call changed.

- Fixed: a write that waited for room could fail for want of a frame after it had taken
  bytes, with the stream still usable and no word of how many. The wait needs no memory
  now.
- Fixed: a stream whose pump gets no memory also ends the transport's output. Bytes that
  the transport held for an `io::more` stayed there until `close()`.
Usage guide unchanged: no call changed.

- Fixed: a write of no bytes whose lease has no memory copied from a null pointer.
Usage guide unchanged: none of its programs writes nothing.

- Fixed: a write whose token was requested before it began is `canceled` with nothing
  taken, and the output goes on. Its bytes were taken and sent, and one with `io::flush`
  or `io::end` said `canceled` and ended the output besides.
Usage guide unchanged: its client gives a write the token of its time limit, after which it
closes the connection.

- The write levels of decision 0293. `io::more` waits in `plain` for the write that
  completes it, where it was sealed at once; new hazard: a promise that nobody keeps
  stands for good. `io::flush` reaches the transport also when nothing waits here. A
  record that another follows at once goes to the transport with `io::more`, so TCP fills
  its segments across them, and an alert with `io::write`.
Usage guide unchanged: its programs write whole messages, for which the levels that they
use mean what they did.

- A pump whose frame or starter gets no memory breaks its stream
  (`out_of_space`, `no_space`): it panicked, or was waited for without an end.
Usage guide unchanged: a stream that throws is handled in the guide already.

- What a read waits on (decision 0244 amendment A4): `read_wait` and `read_wait_hook`. A
  pump hook with `reading(wait)` is told before each transport read whether it waits for
  the peer's flight, a record's rest (the bytes held, the record's length once its header
  is in) or the next record. A hook without it, and `no_pump_hook`, compile as before.
Usage guide unchanged: the hook is for an observer of the wire, which no task in the guide
needs.

- The pump's hook: `stream_state` and `stream` take a fourth parameter, `Hook`
  (`no_pump_hook` by default, which adds nothing), told `sealed(n, queued)` after each seal
  and `written(taken)` after each transport write the pump makes, and `held_plaintext()`;
  an observer places a written byte in the transport's stream with them (the hello-web
  event log's request ends over TLS). The wire is unchanged.
Usage guide unchanged: the hook is for an observer of the wire, which no task in the guide
needs; the guide's streams take the default.

- A usage guide, `USAGE.md`, with its tested examples: a client over io_uring TCP against
  OpenSSL servers that answer, have the wrong name or authority, speak no TLS, hang up or
  are not there (`examples/tls_first.cpp`, `tls_peers.py`), and the simulated pair's
  server and test (`stream_example.cpp`, whose output is checked now). Graded an informed
  demo. The README has its `Names:` line and the common headings. Known hazards, from the
  guide's readers: "A dropped handle closes the connection." and "No wait has a limit of
  its own."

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
