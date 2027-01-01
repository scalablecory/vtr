# tls-stream tests

The evidence behind the Verification summary in `../README.md`. Mutations are in
`mutations.json` (rerun with `tools/mutate.py --spec`); older ones, run before the specs
were kept, are listed in prose below.

## tls_stream_test

The converted byte_stream contract suite (`vtr/io/testing/stream_contract.hpp`, every
case; the fixture declares `buffers_free()`) between a TLS client and server over
simulated streams, ideal and over a transport that splits writes into 700-byte chunks and
accepts 30% of writes partly. The write levels' contract too, whole. Its converted cases
check the kinds: `closed_end_throws`, `misuse_throws`, and `abort_resets_peer` and
`abort_before_read` (the abort reaches the simulated transport, and the peer's TLS read
throws `connection_failure` (`connection_reset`), never end of stream). A static assertion
checks that `io::legacy_stream<tls::stream<...>>`, the form http's server takes, is still
an `io::abortable_stream`. Then:

- flush reaching the transport, a flush write completing only once a busy transport has
  taken it;
- close_notify with the last record and the FIN in one transport write, a shutdown write
  larger than `out` sent whole before the FIN;
- coalescing while the transport is busy (a gated transport);
- the pump's hook: each seal told with its plaintext and where its records end, each
  transport write with its bytes taken (close_notify's counted, not a seal), the plaintext
  not yet sealed held meanwhile; over a transport that accepts part of some writes, the
  hook's count of bytes taken equals the transport's and passes the last seal's place;
- a truncation (`connection_failure`, `connection_reset`, no alert), close_notify during
  the handshake (the same);
- a failed handshake: both sides throw `authentication_failure` with the detail
  `bad_certificate` (also over partial writes, and with the transport busy when the
  alert is written);
- after a fatal alert (a forged record: `bad_record_mac`), every operation on the side
  that sent it throws the same, and the peer's read and write throw it too;
- a transport whose writes throw `io_failure`: a flush write throws it, and a later
  write again;
- misuse: before the handshake each operation throws `state_conflict` (`not_connected`),
  after close `state_conflict` (`closed`), a second handshake `invalid_argument`;
- a write that waits for the transport, canceled by its token, returns `canceled`; a
  later write throws `state_conflict` (`canceled`);
- a read that must wait for room in `out` (the client's data fills `out` to its reserve
  while the transport takes nothing; its answer to the peer's KeyUpdate request takes the
  reserve) returns `canceled` when its token is canceled, and `update_key()` with no room
  returns false; what was written, and a write after it, arrive whole, as they do when
  that read is abandoned; with room it goes on, before the output's rest has gone, and
  neither the peer's end nor a failed output meanwhile loses what had come; behind that
  end or a full `in` a cancellation still ends the read, and the output;
- a handshake canceled while its flight waits returns false; a failed handshake canceled
  while its alert waits throws the alert's kind;
- a record read through a small lease, and a KeyUpdate request answered by the reading
  side.

## tls_stream_levels_test

`tests/tls_stream_levels_test.cpp` (12 cases), the client's writes counted at its
simulated transport, which can be made busy: what is given with `io::more` leaves in one
record with the write after it, and so does a table of pieces (`io::write_all_gather`); a
flush reaches the transport when TLS itself holds nothing, also after a wait for a busy
one; a full buffer of `io::more` is sealed and passed on as `io::more`, which an empty
write redeems below; a write larger than the buffer completes; `io::end` and
`shutdown_write()` let go of what waits; a new key, ours or an answer to the peer's,
leaves it waiting; an alert goes at once; a promise doesn't hold back the write before it;
a write canceled before it took a byte changes nothing.

## tls_stream_abandoned_test

Two cases over a stream that keeps the lease of a read whose task was destroyed: the
server's state and keys are wiped at once, the pages are nobody else's and can be written
until that lease goes, and they are there again after it; without such a read, or after one
that was canceled, they go at once.

## tls_stream_resting_test

13 cases over the same stream, with a client by hand, so that the test says how the bytes
of each record come. Eight sizes of text in four kinds of pieces, three pauses each: the
large buffers are nobody's in the pause, and there again with the first byte, and then the
answer's records are large. What is in the way, each alone: a part of a record or of a
handshake message, text that was half read, a record that the transport hasn't taken, text
that waits for more, either side's end, a read that is under way or was given up. What is
written to a stream that rests, also while the client sends: its records are large from
the next one on, and text that waited for more comes along. The pages that went back, at a
pause, at the second one and at the connection's end, are zeros when they are taken again
(not under the sanitizers, which give others), also after an answer that was put behind a
record under way, and after a handshake message whose connection failed in the same
delivery.

## tls_stream_refused_test

Two cases: a handshake, a message each way and the shutdown, once for each frame that they
ask of the default pool, with that frame refused. Both ends come to their end each time,
and the one whose frame it was is told `out_of_space` (`no_space`). In the second the
client first writes 50,000 bytes with `io::more` into a pipe that holds 20,000: nothing
promised below is left open by a broken stream, and a write that fails took nothing.

## tls_record_test (tls)

`tls/alert.hpp`'s domain: every alert's `to_errc`, the kind `raise_alert` throws with
its code and detail, and the description (`what()`).

## https, https_sim, https_interop

`examples/https`: the HTTP server and client over it on io_uring and on the native stack
in the simulator (with loss, duplication and reordering), curl against the server and the
client against `openssl s_server`.

## The guide's examples

`tls_first_runs` (`examples/tls_first.cpp`, driven by `examples/tls_peers.py` in a network
namespace of its own): a client over io_uring TCP against Python's `ssl` (OpenSSL 3.0.13
here) with an authority and certificates `openssl` makes for each run. It connects and
reads to close_notify; refuses the wrong name (`bad_certificate`) and a stranger's
authority (`unknown_ca`); refuses a plain-text server (`unexpected_message`); reports a
server that hangs up after the handshake as cut off (`connection_reset`), and a closed port
as refused. About a second. `tls_stream_example_runs` checks the simulated pair's output.

## Mutations not in mutations.json

14 run with `tools/mutate.py` before the conversion, 13 killed by `tls_stream_test`: the
flush option, the FIN with the last record, close_notify, the last-write rule, a flush
write waiting for the transport, one pump (coalescing), truncation as connection_reset,
the alert finished after a failure, the peer's alert told from ours, the KeyUpdate answer
sent from a read. They need rewriting as `mutations.json` entries before they can be
rerun.

## Equivalent mutants

The rule that a handshake flight waits for `out` to empty: a peer answers a flight only
after receiving all of it, so `out` is already empty.
