# Phase 11: HTTP/2, QUIC, HTTP/3

- [ ] HTTP/2 with HPACK, flow control, stream limits and prioritization. It reuses the
      HTTP/1.1 client's request API, timing and send path (section below), but not its
      exclusive whole-message serialization or its in-order receive cursor: streams are
      multiplexed, and frame scheduling and flow control need their own scheduler.
      Decision 0048: a separate `http2` library (sans-I/O core, adapters like http's).
  - [x] HPACK (RFC 7541): Appendix C byte for... (done: plan/done/phase-11-http2-http3.md)
  - [x] Connection core, both roles... (done: plan/done/phase-11-http2-http3.md)
  - [x] Server and client adapters, cleartext... (done: plan/done/phase-11-http2-http3.md)
  - [x] HTTP/2 over TLS: ALPN "h2" from the... (done: plan/done/phase-11-http2-http3.md)
  - [ ] Streaming handlers on HTTP/2 (request bodies as they arrive, responses in pieces)
        and a whole-request deadline (README "Known hazards").
  - [ ] The client on the HTTP/1.1 client's request API and send path, once the
        pipelining section below lands (today `http2::client::exchange` has its own).
        The pipelining section has landed (decision 0052); the move is not small (a
        request handle over streams instead of byte positions, timing per stream), so it
        stays a separate item: `pipelined_client::request`'s API and `request_timing`
        are the shape to follow.
  - [ ] Adversarial review (fresh session); until then `partial: adversarial review not
        run`.
- [ ] Prepared header sets for HTTP/2 and HTTP/3 (phase 7 concept): with the dynamic table
      off, headers are pre-encoded (static-table indices, literals, Huffman) at compile
      time into HPACK and QPACK field-section images, ready to frame.
  - [x] HPACK images (`vtr/http2/prepared.hpp`)... (done: plan/done/phase-11-http2-http3.md)
  - [ ] QPACK images, with HTTP/3.
- [x] Write options on QUIC streams... (done: plan/done/phase-11-http2-http3.md)
- [ ] `quic`: transport, streams, recovery, congestion control, migration. Decision 0063:
      a sans-I/O `quic` library over caller storage; TLS behind a narrow interface.
  - [x] Packet protection (RFC 9001): RFC... (done: plan/done/phase-11-http2-http3.md)
  - [ ] Transport (RFC 9000, 8999): codecs, connection IDs, streams and flow control,
        the state machines, idle timeout, closing and draining, stateless reset, Version
        Negotiation, Retry, path validation and migration, anti-amplification; every
        nameable peer misbehaviour answered with its error (`quic_misbehaviour_test`).
        partial: landed, but `rfc9000.md` rows are untested in part (blocked frames,
        Retire Prior To's frames, PATH_* datagram size, the 9.4 reset on migration,
        closing-state CONNECTION_CLOSE repeats, max_ack_delay timing, NO_VIABLE_PATH).
  - [ ] Recovery and congestion control (RFC 9002): RTT, loss detection, PTO, NewReno,
        persistent congestion; matrix `rfc9002.md`. CUBIC not offered (tcp's is not
        shareable, decision 0063). partial: a time-threshold loss, the PTO reset rules
        and the client's anti-deadlock probe are untested in the connection
        (`rfc9002.md` rows 6, 8, 10).
  - [ ] Server endpoint and the datagram driver over `io::datagram_socket`; simulated twin
        (`quic_adapter_test`); fuzz target `quic_packet_fuzz`; benchmark; matrix
        `rfc9000.md`; a handshake deadline and Retry under slot pressure (P11Q-2, P11Q-32,
        P11Q-33 fixed). partial: the benchmark has no recorded numbers yet.
  - [ ] The real TLS 1.3 adapter: `libraries/security/tls`'s handshake behind
        `quic::tls_session` (CRYPTO per level, secrets per level, the
        quic_transport_parameters extension 0x39, ALPN), once the TLS state machines land;
        until then the transport is tested against a test double and RFC 9001's vectors.
        Then interop against another QUIC implementation. (2026-12-12) Landed: the TLS
        library's QUIC mode (`tls::with_quic`, decision 0075; `tls_quic_test`, 13 cases)
        and `vtr/quic/tls_adapter.hpp` (`quic_tls_test`, 10 cases; `quic_adapter_test`'s
        simulator case, clean and lossy); `quic_hq` (HTTP/0.9 on io_uring) interoperates
        with aioquic 1.9.3 both ways (`quic_interop`, including no_application_protocol
        0x178 for an h3-only client); `rfc9001.md` rows 7, 28 to 30, 33 to 37 met; 17
        mutations killed (`libraries/security/tls/tests/quic_mutations.json`, two in
        `libraries/net/quic/tests/mutations.json`). 0-RTT and client certificates not
        offered. Reviewed with HTTPS over HTTP/2 in
        `plan/reviews/2026-12-12-p11-tls-quic-h2.md`; its fixes below.
  - [ ] Fixes for the TLS/QUIC/h2 review (`plan/reviews/2026-12-12-p11-tls-quic-h2.md`),
        each with a test that fails without it (`tools/mutate.py`); decision 0075
        amendment 1 (proposed).
    - [x] P11T-1: a NewSessionTicket whose... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-2: the client's ClientHello... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-3: a post-handshake CertificateRequest... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-4: `with_record_size_limit<with_quic<P>, N>`... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-5: `Params` is a template... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-6: after a HelloRetryRequest... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-7: the server session's... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-8: `https.cpp` sizes its pools... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-9: `h2_interop_test.py` checks... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-10: CRYPTO data past the end... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-11: the server wipes the... (done: plan/done/phase-11-http2-http3.md)
    - [ ] P11T-12: `quic_hq` generates a `GET /N` answer as it writes it (a request holds
      its line and greeting only), a stream past the eight request slots is refused with
      STOP_SENDING and RESET_STREAM, and `max_streams_bidi` is the slot count. partial:
      the refusal is a guard the peer's stream limit keeps unreachable; it has no test.
    - [x] P11T-13: `quic_interop` adds... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-14: `rfc9001.md` rows 38 (4.4)... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-15: `provider.hpp`'s and `tls_adapter.hpp`'s comments match the code.
    - [x] P11T-16: `https.cpp`'s pool comments and the README's h2spec claim.
    - [x] P11T-17: the `Params` bound before the copy is killed by the P11T-5 test.
    - [x] P11T-18: the `Ticket` bound is... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-19: QUIC `emit`'s `!w.ok()` is... (done: plan/done/phase-11-http2-http3.md)
    - [x] P11T-20: the client's refusing... (done: plan/done/phase-11-http2-http3.md)
  - [x] Adversarial review (fresh session)... (done: plan/done/phase-11-http2-http3.md)
  - [x] Fixes for that review, each with the... (done: plan/done/phase-11-http2-http3.md)
- [ ] HTTP/3 with QPACK. It and the pool below start after
      [phase 11b](phase-11b-io-model.md)'s prototype has its verdict (the owner,
      2026-12-13), so that they are written once, on the stream contract that stands.
- [ ] Protocol negotiation and pooled connections across versions, with per-core shards.
  - [ ] Finding HTTP/3: `Alt-Svc` (RFC 7838) in both roles, and HTTPS/SVCB resource
        records (RFC 9460) in `dns`. Without one of these, negotiation stops at ALPN,
        which covers only HTTP/1.1 and HTTP/2 (gap review GAP-4). The server half is
        12g's fixed host field (decision 0108 item 17: `server_settings::always_fields`,
        no parser); the client half stays here.
        - [ ] 0108 A3: the client parses ALTSVC frames (stream 0 with origin, and per
              stream) into the same alternative-service cache as the header, and
              upgrades by them; fuzzed.
  - [ ] Happy Eyeballs (RFC 8305) as the pool's policy for establishing connections
        (GAP-16).
- [ ] BBR-family congestion control, WebSockets; WebTransport as standards mature.
  - [ ] The three carriers WebSockets run on (GAP-3):
    - the `101` upgrade and the `CONNECT` tunnel in the HTTP/1.1 server and client;
    - extended CONNECT (RFC 8441) in `http2`;
    - RFC 9220 over HTTP/3.

    permessage-deflate (RFC 7692) follows phase 12d's `compress`.
- [ ] EDNS(0) (RFC 6891) in `dns`, beside the TCP fallback, followed by DNS over TLS
      (RFC 7858) on `tls`'s client stream (GAP-5; moved from phase 10 on 2026-12-13).
- [ ] DNS over HTTPS (RFC 8484) on the HTTP/2 client, and DNS over QUIC (RFC 9250) on
      `quic` (GAP-5).
- [ ] UDP segmentation and receive offload (`UDP_SEGMENT`, `UDP_GRO`) and multishot
      `recvmsg` in `uring::udp_socket`, measured with QUIC (GAP-27 item 3).
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), each landing with its
      library:
  - the QUIC interop runner and h3spec;
  - the shared HPACK test cases (hpack-test-case is used already) and the QPACK
    interop files;
  - the Autobahn suite for WebSockets in both roles;
  - surveys of the tests of quiche, quinn, ngtcp2/nghttp3, msquic, quic-go, nghttp2 and
    h2o.
- [ ] Verification that single-protocol builds carry none of the other protocols.
  - [x] HTTP/1.1 and HTTP/2: `http2_only_footprint`... (done: plan/done/phase-11-http2-http3.md)
  - [ ] HTTP/3 and QUIC, when they exist. QUIC's half: `http_hello_no_quic_footprint` and
        `http2_hello_no_quic_footprint`; check-deps forbids `http` and `http2` from
        depending on `quic`.

## HTTP/1.1 pipelining and the shared send path

Source: the owner's note `~/Documents/Research To Follow Up On/HTTP Pipelining.md`
(a client pipelining design, written without knowledge of this code). This section is
its ideas fitted to the code, evaluated 2026-12-09. It comes before HTTP/2 because
HTTP/2's client reuses its request API, timing and send path.

Where the code stands:
- `http::client` (`libraries/net/http/include/vtr/http/client.hpp`) has one owner and one
  request at a time, with no pipelining.
- Already present, as the note asks: the request head is serialized into the request
  buffer and leaves with the first content; body writes are copied, owned (the head in
  the lease's headroom: one send) or borrowed; `flush()` passes `write_option::flush`
  (decision 0027); framing is Content-Length or chunked with trailers; responses are
  parsed strictly with 1xx skipped.
- Missing:
  - Serialization never overlaps I/O: a full buffer is sent and awaited before `write`
    returns.
  - Several coroutines cannot share a connection.
  - `Expect: 100-continue` is not supported, and the client does not watch for an early
    final response while uploading.
  - There is no gather write: a borrowed chunk goes out as three sends (size line, data,
    CR LF), in the server's streamed responses too.
- The server reads pipelined requests (`http_test` "server answers pipelined keep-alive
  requests"), but sends each response as soon as it is built, even when the next request
  is already complete in its buffer.

Adopted from the note, with what the code changes about it:

- [x] **Decision record first**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Gather writes in the stream contract** (`io::byte_stream` writes one lease at a... (done: plan/done/phase-11-http2-http3.md)
      - [ ] TLS (phase 10) frames a gather into records without joining it first: its
            stream adapter does not exist yet.
      - [ ] The server's head (and buffered prefix) with a borrowed body still goes as its
            own send before the body's gather: putting it in the gather needs the gather
            table without a second response buffer while the prefix is held (M3 review
            M3N-11).
- [x] **Pipelined client**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Flush reservation**... (done: plan/done/phase-11-http2-http3.md)
- [x] **`Expect: 100-continue` and early final responses** in the pipelined client... (done: plan/done/phase-11-http2-http3.md)
- [x] **Optional per-request timing**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Tests**... (done: plan/done/phase-11-http2-http3.md)
- [ ] **Benchmark.** `http_pipeline_bench` (sequential; pipelined with one and with
      eight coroutines; sends per request checked) and `http_bench` (server sends per
      eight pipelined responses) landed (their numbers moved to 13k, 2026-12-14); open:
      - [ ] contention, mixed streaming, bytes copied, executor hops and latency
            percentiles are not yet benchmarked; a single-buffer configuration needs a
            build option the client does not have (it always has two).

      Sequential, single-buffer pipelined and double-buffer pipelined
      configurations, measured at low load, under contention, and with mixed streaming:
      - requests per second;
      - sends per request;
      - bytes copied;
      - suspensions and executor hops;
      - latency percentiles.

      Numbers go in the `http` README. The note's "up to 2×" overlap is a bound to test,
      not a claim.
- [x] **Server: pipelined responses batched by the same rule**... (done: plan/done/phase-11-http2-http3.md)

Not adopted, by the note's own conditions:
- Ring and pooled buffer strategies, until measurements show double buffering falls
  short.
- A general request lifecycle observer.
- Arrival timestamps taken from the NIC: they belong to a transport capability, with
  phase 13's hardware timestamping.
