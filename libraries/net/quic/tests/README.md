# quic tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/quic/tests/mutations.json`); the
TLS side's QUIC mode has its own in `libraries/security/tls/tests/quic_mutations.json`.

## quic_protection_test

RFC 9001 Appendix A byte for byte: the Initial secrets, keys, IVs and hp keys (A.1); the
client's and the server's Initial packets protected and opened again (A.2, A.3); the
Retry tag (A.4); the ChaCha20-Poly1305 short header packet and the key update secret
(A.5); AES-256-GCM, tampering, header protection bounds.

## quic_codec_test and quic_recovery_test

`quic_codec_test`: RFC 9000 A.1's integers, A.2 and A.3's packet numbers, every header
type and truncation, every frame written and parsed back, 20 malformed frames, every
transport parameter rule. `quic_recovery_test`: RFC 9002's RTT and NewReno arithmetic.

## quic_connection_test

42 cases. The connection's own third Initial (after two PTOs) is RFC 9001 A.2's packet
byte for byte, and a server opens A.2's packet and hands the exact ClientHello to TLS;
handshakes; max_udp_payload_size advertising the receive limit (else the send size), and a
limit under the send size or past 65527 refused, at both edges; 100 KB transfers each way;
a long stream's larger send ring, lent when its own holds it back, given back at its end
and at a reset, over six lossy seeds, and with a pool that has none; the write options;
twelve fixed seeds of a link with 10% loss, 5% duplication, 20% reordering and 3%
corruption, and one with 30% loss; small flow-control windows; stream limits; RESET_STREAM
and STOP_SENDING; key updates by either side and by interval; migration; idle timeout;
closing; stateless reset; Version Negotiation (and one not echoing our IDs); Retry (and
one whose SCID is our DCID); the 3x amplification limit; three cipher suites;
STREAMS_BLOCKED once per limit; the idle timeout's three-PTO floor; the server's padding
of ack-eliciting Initials; the confidentiality limit forcing key updates; failed path
validation on either side (RFC 9000 9.3.2), a server with disable_active_migration, NAT
rebinding against intentional migration (9.5); a lost RETIRE_CONNECTION_ID; a long outage
detected as persistent congestion; a server resending its lost flight when a client
Initial repeats the ClientHello, at most three times (RFC 9002 6.2.3).

The harness fails a run that floods (256 datagrams from one side at one instant) or
stops virtual time, so a send loop is a failed check, not a hang. The test link's own
`link_config::valid` is checked too.

## quic_misbehaviour_test

39 cases (the integrity limit among them): each nameable peer misbehaviour (flow control
at both levels, stream limits, stream states, final sizes, ACKs of unsent packets, frames
only a server sends, CID retirement and issue abuse, a repeated NEW_CONNECTION_ID for an
ID we retired, unknown and truncated frames, reserved bits, empty packets, CRYPTO
overflow, STREAM in an Initial, a coalesced packet with another DCID, TLS alerts, a bad
Finished, a session complete without 1-RTT secrets, missing and invalid transport
parameters, a second key update before our ACK) closes with the error RFC 9000 names, and
the frame type; old-phase packets open with the previous key; only authenticated
datagrams earn amplification credit; resource exhaustion (retirement loops against the
issue budget, PATH_CHALLENGE floods, reassembly ranges, whose dropped fragments come
again from a real sender, packet number gaps, a full sent-packet ring, slots) leaves the
connection working.

## quic_endpoint_test

Routing, slots, short Initials and short first DCIDs, Version Negotiation, stateless
reset size and rate, a reset loop that shrinks to nothing, Retry tokens, Retry under slot
pressure, a spoofed Initial that cannot hold the only slot, the handshake deadline.

## quic_adapter_test

The simulated twin: a client and an endpoint on the simulator's datagram sockets and the
executor's timers, a clean link and four seeds of jitter, 8% loss and 5% duplication; a
datagram runs only its own connection's handler; a connection the idle timeout closes, its
client gone without a CONNECTION_CLOSE and no other slot or datagram to turn the loop,
runs its handler once more, which sees the closed event; and the same with the TLS
library's handshake (`quic_hq`'s composition: certificates, ALPN hq-interop), clean and
lossy. An empty datagram pool (decision 0124): five datagrams each dropped into the
reserve and counted, no timer armed and no virtual time spent, then a handshake once
buffers are back; a send the socket refuses with `no_buffer_space` dropped with the
receive posted at once, while a refused receive still backs off; with no buffer at all,
the wait is on the connection's own timer.

## quic_tls_test

QUIC over the TLS library (`tls_adapter.hpp`) in the in-memory harness: a
certificate-authenticated handshake and 100 KB each way, the server over
`tls::with_quic_option` (its machine the TCP server's type), each of the three suites, a
HelloRetryRequest, six lossy seeds, Retry (retry_source_connection_id authenticated),
resumption with a ticket from a CRYPTO frame at 1-RTT; no ALPN protocol in common
(CRYPTO_ERROR 0x178 on both sides), an unknown CA and a wrong name (the client's alert),
a session's protocol violation (PROTOCOL_VIOLATION, not CRYPTO_ERROR).

## quic_interop

Exit 77 without aioquic or openssl. aioquic 1.9.3's client against `quic_hq serve` (two
requests, 50 KB, and an h3-only client refused with 0x178), and `quic_hq get` against
aioquic's server (a greeting and 70 KB). aioquic is found in `$VTR_AIOQUIC_PYTHON` or
`~/.local/opt/aioquic-*/bin/python` (a venv installed from PyPI wheels whose SHA-256
matched PyPI's published digests).

## quic_h3spec

Exit 77 without the pinned h3spec 0.1.15 (decision 0220). h3spec's "QUIC servers" group
against `quic_hq serve` through `tools/interop/h3spec.py`: 42 cases pass; the KeyUpdate
in Handshake case is a finding (RFC 9001 4.1.3) and the 0-RTT case pending (no early
data), as the driver lists them.

## quic_runner_<peer>_<case>

Exit 77 without the QUIC interop runner, its pinned images or Docker (decision 0221;
`tools/interop/fetch-interop-runner.sh`). The http3 case's server is hello-web's
`hello_web_qns`, so `examples/hello-web` registers it. Each is one runner case with
`quic_hq serve` in its image as the server and quic-go's or ngtcp2's client, through
`tools/interop/interop_runner.py`; labelled `interop-runner`, run in the last line's stage
of that name, one at a time. 40 tests (20 cases against each peer), 571.9 s in all on
2026-12-23. Thirteen cases succeed against both, and rebind-port and rebind-addr against
ngtcp2 (32.7 s and 33.9 s, since `quic_hq` advertises its 2048-octet buffers as
max_udp_payload_size); ecn, rebind-port and rebind-addr against quic-go, zerortt, v2 and
connectionmigration are findings (the driver's `FINDINGS`, phase 11); handshakeloss and
handshakecorruption take over a minute and are not registered.

## Fuzzing and examples

`quic_packet_fuzz` (headers, frames, transport parameters, the endpoint, a client's
Initial-level frame processing, raw datagrams), 22 seeds in `fuzz/corpus`. Examples:
`quic_initial` (a first flight, no network), `quic_hq` (HTTP/0.9 over QUIC with real TLS
on io_uring; `--self-test` runs in ctest as `quic_hq_runs`: two fetches, then a crowd of
one request stream more than the server's request slots, its server's stream limit raised
for it, so the extra stream's refusal, STOP_SENDING and RESET_STREAM with the refused
code, is seen and the others still answered; its output is `examples/hq.out`). The usage
guide's examples, each compared with its `.out`: `quic_first_runs` (a question and its
answer over io_uring with TLS, and a server name the certificate does not hold, refused
with `bad_certificate`) and `quic_thermometer_test_runs` (the same applications over the
harness's link, twenty seeds with 20% loss, each ending answered and closed with code 0).

A harness boundary, not a coverage gap: a packet injected into the client makes it
acknowledge packet numbers the server never sent (correct, RFC 9000 13.1), so
`quic_connection_fuzz` stops passing each side's own answers to the other; both sides'
input paths are still reached.

## Equivalent mutants

The eviction's own requeue of the evicted record's frames (`slot_for_record`) is an
equivalent mutant: records are evicted only by PTO probes, and the PTO has just requeued
the same oldest record. The requeue stays as a guard for any evicting sender, and is not
in `mutations.json`.
