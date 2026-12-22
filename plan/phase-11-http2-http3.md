# Phase 11: HTTP/2, QUIC, HTTP/3 (M5)

What hello-web (M5) needs of HTTP/2, QUIC and HTTP/3: HTTP/2's remainder, QUIC to
implemented, and HTTP/3 with QPACK after phase 11b's verdict. On 2026-12-17, when the
phases were aligned with the milestones, the rest moved: encrypted DNS to 11d (M7), the
benchmarks, single-protocol footprint checks, UDP offload and the gather-write gaps to
12h (M6), and the pool, WebSockets and BBR to 11e (M18). The HTTP/1.1 pipelining
section below keeps its analysis; its items are ticked, and its benchmark moved to 12h.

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
- [ ] HTTP/3 with QPACK. It and the pool (phase 11e since 2026-12-17) start after
      [phase 11b](phase-11b-io-model.md)'s prototype has its verdict (the owner,
      2026-12-13), so that they are written once, on the stream contract that stands.
      Decision 0125.
  - [x] `field-coding`: HPACK's prefix integers, string literals and Huffman code moved
        out of `http2` for QPACK to share (decision 0125 item 1). hello_web on
        kvm-x86_64: .text +48, .rodata +8, `hpack::decoder::decode` +33; the moved
        symbols are the same size.
  - [x] `qpack` (RFC 9204): static and dynamic tables, decoder and encoder with every
        instruction, blocked sections and error codes, sans-I/O over caller storage;
        `qpack_fuzz`; RFC 9204's Appendix B examples; matrix `rfc9204.md`; the qifs
        corpus (`qpack_qifs_test`); `qpack_bench` with first numbers.
  - [x] `http3` (RFC 9114), the server: the frame codec (DATA, HEADERS, SETTINGS,
        GOAWAY, MAX_PUSH_ID; CANCEL_PUSH refused), the control stream and the SETTINGS
        exchange, the QPACK streams, request streams decoded into `http::request_head`
        and responses encoded, every connection and stream error with its code, 413, 431
        and 503; `http3_frame_fuzz`; matrix `rfc9114.md`. Tested over quic's in-memory
        harness with a scripted client (`http3_connection_test`).
    - [x] `http3_bench` first numbers in the README: 1437.9 ns for 64 DATA frames of
          1 KiB, 43590.9 ns for a GET over the in-memory QUIC link.
    - [ ] Request trailers are decoded and dropped, not given to the handler; responses
          carry none.
  - [ ] `web::h3{}`: the same handler object over HTTP/3 (decision 0125 item 8), the
        awaited, streaming and pulling handler kinds, and the hello-web twin over it.
    - [ ] `respond` reserves the whole response at once, so it cannot stream: the
          streaming and pulling kinds need a header step and a body step, each able to
          refuse without changing state. Every http3 write flushes (quic holds
          `write_option::none` writes for batching).
    - [ ] hello-web's footprint gate forbids the `http3` and `qpack` namespaces: h3 is a
          variant macro with a footprint gate of its own.
    - [ ] The twin needs quic over the simulated network's datagrams; check whether a
          driver exists before planning it (the batch used only quic's in-memory
          harness, whose storage slots must cover the stream limits).
  - [ ] Alt-Svc advertisement from the HTTP/1.1 and HTTP/2 servers (`web`'s responses;
        http3 needs nothing for it).
  - [ ] Interop with curl and aioquic, and h3spec (decision 0125 item 12). aioquic needs
        a decision record; curl needs a build with HTTP/3.
  - [ ] QPACK images with HTTP/3 (the prepared-header item above).
  - [ ] Adversarial review (fresh session) of `field-coding`, `qpack` and `http3`;
        until then `partial: adversarial review not run`.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), each landing with its
      library:
  - the QUIC interop runner and h3spec;
  - the shared HPACK test cases (hpack-test-case is used already) and the QPACK
    interop files;
  - surveys of the tests of quiche, quinn, ngtcp2/nghttp3, msquic, quic-go, nghttp2 and
    h2o.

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
- [x] **Pipelined client**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Flush reservation**... (done: plan/done/phase-11-http2-http3.md)
- [x] **`Expect: 100-continue` and early final responses** in the pipelined client... (done: plan/done/phase-11-http2-http3.md)
- [x] **Optional per-request timing**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Tests**... (done: plan/done/phase-11-http2-http3.md)
- [x] **Server: pipelined responses batched by the same rule**... (done: plan/done/phase-11-http2-http3.md)

Not adopted, by the note's own conditions:
- Ring and pooled buffer strategies, until measurements show double buffering falls
  short.
- A general request lifecycle observer.
- Arrival timestamps taken from the NIC: they belong to a transport capability, with
  phase 13's hardware timestamping.
