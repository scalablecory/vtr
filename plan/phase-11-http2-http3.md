# Phase 11: HTTP/2, QUIC, HTTP/3

- [ ] HTTP/2 with HPACK, flow control, stream limits and prioritization. It reuses the
      HTTP/1.1 client's request API, timing and send path (section below), but not its
      exclusive whole-message serialization or its in-order receive cursor: streams are
      multiplexed, and frame scheduling and flow control need their own scheduler.
      Decision 0048: a separate `http2` library (sans-I/O core, adapters like http's).
  - [x] HPACK (RFC 7541): Appendix C byte for byte, the hpack-test-case corpus, Huffman
        both ways, bounded decoding (HPACK bombs counted, not stored).
  - [x] Connection core, both roles (RFC 9113): every frame type and its connection or
        stream errors, SETTINGS sync, windows to 2^31-1, CONTINUATION, GOAWAY, request and
        response validation; abuse budgets (CONTINUATION floods, rapid reset
        CVE-2023-44487, PING/SETTINGS/control floods, oversized blocks); RFC 9218
        priorities (RFC 7540's ignored). Matrices `rfc9113.md`, `rfc7541.md`.
  - [x] Server and client adapters, cleartext prior knowledge (h2c, RFC 9113 3.3); the
        server calls the buffered HTTP/1.1 handler type; simulated twin
        (`http2_adapter_test`); `http2_hello` on io_uring passes h2spec 2.6.0 (146/146)
        and curl `--http2-prior-knowledge` (`http2_interop`); fuzz targets
        `http2_connection_fuzz`, `http2_hpack_fuzz`; a benchmark.
        - [ ] The benchmark's first numbers (not yet measured).
  - [x] HTTP/2 over TLS: ALPN "h2" from the TLS library, then h2spec over TLS.
        (2026-12-12) `examples/https` builds `https_h2`: the server offers "h2" and
        "http/1.1" and serves an "h2" connection with `http2::serve_connection`
        (`https_app::serve`'s H2 parameter; the HTTP/1.1 build links no http2,
        `https_footprint_no_h2`); simulated twin `https_h2_sim` (clean and four lossy
        seeds); `https_h2_interop`: curl `--http2` (ALPN h2, three requests on one
        connection, a POST) and `--http1.1` against the same server, and h2spec 2.6.0
        `-t` 146/146 through a TLS 1.2-to-1.3 relay (h2spec's Go TLS stops at 1.2; the
        server is TLS 1.3 only). ALPN's matrix `rfc7301.md`.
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
  - [x] HPACK images (`vtr/http2/prepared.hpp`): compile time and `prepare_into`, refused
        fields refused at compile time (`http2_prepared_refused_*`), used by
        `http2::response::use`.
  - [ ] QPACK images, with HTTP/3.
- [x] Write options on QUIC streams: `flush_and_shutdown_write` sets FIN on the last
      STREAM frame, and buffered stream data is coalesced into as few packets as fit.
      (`quic_connection_test` "quic write options: ...")
- [ ] `quic`: transport, streams, recovery, congestion control, migration. Decision 0063:
      a sans-I/O `quic` library over caller storage; TLS behind a narrow interface.
  - [x] Packet protection (RFC 9001): RFC 9001 Appendix A byte for byte (A.1 to A.5),
        three suites, header protection, Retry integrity, key update, AEAD limits; matrix
        `rfc9001.md` (its TLS rows are met with the TLS adapter, below).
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
    - [x] P11T-1: a NewSessionTicket whose early_data is not 0xffffffff is
      PROTOCOL_VIOLATION; 0xffffffff is kept ("quic: a NewSessionTicket whose early_data
      is not 0xffffffff is PROTOCOL_VIOLATION (RFC 9001 4.6.1)"; `rfc9001.md` row 39).
    - [x] P11T-2: the client's ClientHello scratch is `Ticket + 1024` (a template
      parameter), and a ClientHello that still does not fit goes without the session (a
      full handshake, `resumption_dropped()`), so a server's ticket cannot stop
      reconnects ("quic tls: a kept ticket of any size starts the next connection
      (resumed or full)"; "quic: a kept ticket too large for the ClientHello's scratch: a
      full handshake, not a failure").
    - [x] P11T-3: a post-handshake CertificateRequest is PROTOCOL_VIOLATION ("quic: a
      post-handshake CertificateRequest is PROTOCOL_VIOLATION (RFC 9001 4.4)"; row 38).
    - [x] P11T-4: `with_record_size_limit<with_quic<P>, N>` does not compile, nor does a
      hand-made provider with both ("quic: with_record_size_limit and with_quic do not
      combine, in either order"; a compile-time check: without `!is_quic<P>` the test's
      static_assert stops the build, which `tools/mutate.py` reports as invalid, so the
      mutation is not in the spec).
    - [x] P11T-5: `Params` is a template parameter of both sessions (default 1024); more
      is CRYPTO_ERROR internal_error on that side ("quic tls: transport parameters larger
      than the session's Params fail the handshake").
    - [x] P11T-6: after a HelloRetryRequest the server gives QUIC only the second
      ClientHello's parameters, once ("quic: after a HelloRetryRequest the server hands
      QUIC the second ClientHello's transport parameters only").
    - [x] P11T-7: the server session's `Scratch` default is 8192, the connection's default
      `CryptoBuffer`; the real limit (the whole Handshake flight in the level's CRYPTO
      buffer) is documented and tested ("quic tls: a server flight larger than the
      connection's CRYPTO buffer fails with internal_error").
    - [x] P11T-8: `https.cpp` sizes its pools from the slot count: HTTP/1.1 one
      connection and two response buffers per slot, HTTP/2 `h2_conn_buffers(slots)` (two
      frame buffers and `h2_request_buffers` = 2 bodies per connection) ("https-sim: a
      connection holding request bodies leaves a new connection its buffers",
      `https_h2_sim`).
    - [x] P11T-9: `h2_interop_test.py` checks the relay's view (every connection
      negotiated h2 with the server, no TLS error on the server's side) and the server's
      counters and exit status after SIGTERM (no failed handshake, no TLS alert sent or
      received); the README says what the h2spec run proves and what it does not. The
      relay's own OpenSSL refuses the server's data after the relay's close_notify
      (APPLICATION_DATA_AFTER_CLOSE_NOTIFY, a half-close RFC 8446 6.1 allows); those are
      counted apart, and none came before the relay closed.
    - [x] P11T-10: CRYPTO data past the end of a level TLS has left, with a gap, is
      PROTOCOL_VIOLATION ("quic misbehaviour: Initial CRYPTO past the ClientHello, after
      the server reads Handshake, is PROTOCOL_VIOLATION (RFC 9001 4.1.3)"; row 40).
    - [x] P11T-11: the server wipes the resumption master secret once its tickets are out
      ("quic: the server wipes the resumption master secret once its tickets are out").
    - [ ] P11T-12: `quic_hq` generates a `GET /N` answer as it writes it (a request holds
      its line and greeting only), a stream past the eight request slots is refused with
      STOP_SENDING and RESET_STREAM, and `max_streams_bidi` is the slot count. partial:
      the refusal is a guard the peer's stream limit keeps unreachable; it has no test.
    - [x] P11T-13: `quic_interop` adds resumption with the other side's ticket (aioquic's
      carry early_data 0xffffffff), a HelloRetryRequest and a Retry, each way. It found
      that `quic_hq serve` issued no tickets (no ticket sealer); it now does.
    - [x] P11T-14: `rfc9001.md` rows 38 (4.4), 39 (4.6.1), 40 (4.1.3 gaps); row 37 cites
      "quic: a received EndOfEarlyData is unexpected_message (RFC 9001 8.3)"; row 33 says
      what the aioquic interop covers.
    - [x] P11T-15: `provider.hpp`'s and `tls_adapter.hpp`'s comments match the code.
    - [x] P11T-16: `https.cpp`'s pool comments and the README's h2spec claim.
    - [x] P11T-17: the `Params` bound before the copy is killed by the P11T-5 test.
    - [x] P11T-18: the `Ticket` bound is killed by "quic tls: a ticket larger than the
      client session's Ticket is not kept".
    - [x] P11T-19: QUIC `emit`'s `!w.ok()` is killed by the P11T-2 tests (a ClientHello
      too large for the scratch).
    - [x] P11T-20: the client's refusing `peer_parameters` is killed by "quic: a client
      handler that refuses the server's parameters fails with internal_error".
  - [x] Adversarial review (fresh session): `plan/reviews/2026-12-12-p11-quic.md`
        (2026-12-12): 3 confirmed bugs, 2 plausible, 5 hazards, 1 performance, 1 tooling;
        12 of 14 review mutations survived.
  - [x] Fixes for that review, each with the test that fails first (placed by Claude under
        the delegation, 2026-12-12). Each fix's mutation is in `tests/mutations.json`.
    - [x] P11Q-1: a full set of receive ranges drops an out-of-order STREAM or CRYPTO
      fragment that is then acknowledged, so the stream stalls for good. The packet is
      no longer acknowledged, so it comes again ("quic exhaustion: fragments past the
      reassembly ranges come again from a real sender", "... a packet whose fragment did
      not fit the ranges is not acknowledged"); decision 0063 and the README corrected.
    - [x] P11Q-2, P11Q-33: one spoofed Initial holds an endpoint slot for the idle timeout.
      `config::handshake_timeout` (10 s); Retry when free slots fall to
      `endpoint_config::retry_reserve` (0: none free); a client with a valid token takes
      an unvalidated handshake's slot ("quic endpoint: a spoofed Initial cannot hold the
      only slot (Retry when full)", "quic handshake: one that stalls ends at the
      handshake timeout, not the idle timeout").
    - [x] P11Q-3: a `tls_session` that completes without 1-RTT secrets closes with
      CRYPTO_ERROR (internal_error), both roles ("quic misbehaviour: a TLS session
      complete without 1-RTT secrets is CRYPTO_ERROR").
    - [x] P11Q-20, P11Q-21: a retired connection ID is no longer re-installed by a repeated
      NEW_CONNECTION_ID ("quic misbehaviour: a repeated NEW_CONNECTION_ID does not revive
      an ID we retired"); a server keeps its ID for a new peer address only on a NAT
      rebinding and otherwise needs a spare one or does not follow ("quic migration: NAT
      rebinding keeps the connection ID; a new one needs a spare (9.5)").
    - [x] P11Q-30: a test kills each surviving review mutation (key update twice,
      previous-key opens, Retry SCID, Version Negotiation echo, coalesced DCID, failed
      path validation, `disable_active_migration`, authenticated amplification credit,
      persistent congestion, Initial padding, the reassembly drop count). The persistent
      congestion test found a bug: ACK-only packets (unrecorded) broke the run of lost
      packets, so a sender that had acknowledged anything never detected it; fixed.
    - [x] P11Q-31: `rfc9001.md` (33 rows) and `rfc9002.md` (24 rows), written by hand.
    - [x] P11Q-32: client Initial DCIDs under 8 bytes refused and counted.
    - [x] P11Q-34: retirements are tracked until acknowledged; a lost RETIRE_CONNECTION_ID
      is sent again and never closes the connection ("quic migration: a lost
      RETIRE_CONNECTION_ID is sent again until acknowledged").
    - [x] P11Q-40: `driver::serve` runs the handler and send loop of the connection a
      datagram went to (and of those whose timer is due), not of every slot ("quic
      adapter: a datagram runs its own connection's handler, not every slot's").
    - [x] P11Q-50: `tools/probe.py` hides `undefined reference` lines of a failed link.
      It now keeps them (and lld's `undefined symbol`).
    - [x] Found on the way: `tools/check.py gate` passed when building a component's
      tests failed in a fresh build directory (the tests it did not build dropped out of
      the run); now the gate fails.
- [ ] HTTP/3 with QPACK. It and the pool below start after
      [phase 11b](phase-11b-io-model.md)'s prototype has its verdict (the owner,
      2026-12-13), so that they are written once, on the stream contract that stands.
- [ ] Protocol negotiation and pooled connections across versions, with per-core shards.
  - [ ] Finding HTTP/3: `Alt-Svc` (RFC 7838) in both roles, and HTTPS/SVCB resource
        records (RFC 9460) in `dns`. Without one of these, negotiation stops at ALPN,
        which covers only HTTP/1.1 and HTTP/2 (gap review GAP-4).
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
  - [x] HTTP/1.1 and HTTP/2: `http2_only_footprint` (no HTTP/1.1 parser in `http2_hello`)
        and `http1_only_footprint` (no HTTP/2 or HPACK in `http_hello`); check-deps
        forbids `http` from depending on `http2`.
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

- [x] **Decision record first** (decision 0052). It settles:
      - the shared-connection API: send ownership, receive ownership and the flush
        reservation, as awaitables on `sync::wait_list` (intrusive, cancellation-safe
        waiters; `libraries/core/sync`);
      - the batching rule and the buffer strategy;
      - whether today's `http::client` becomes the sequential scheduler of the same engine
        or stays a separate, smaller type.

      Constraints it must meet:
      - Pay-for-use: a sequential-only composition carries no send queue, second buffer,
        reservation or watermark state, checked with footprint `sizeof` and symbols.
      - Connections are core-affine (decision 0029), so the note's cross-thread
        marshalling is out of scope.
      - Ownership held across `co_await` is a coroutine wait list, not the ordinary
        mutex the architectural rules forbid. A bounded handoff budget keeps a chain of
        writers from starving receive processing and completions.
- [x] **Gather writes in the stream contract** (`io::byte_stream` writes one lease at a
      time). An ordered write of several leases, owned or borrowed, as one operation.
      Done: `io::write_gather` landed in phase 9 on uring (`sendmsg`), the native stack
      and the simulator, each passing the stream contract's `gather_sends`; decision 0052
      records it as an extension of 0027. First users: the server's and the client's
      chunked borrowed writes (one send), and the client's buffered prefix (the head too)
      with large borrowed content (one gather, `http_client_test` "a borrowed body leaves
      with the buffered head and its framing in one write").
      - [ ] TLS (phase 10) frames a gather into records without joining it first: its
            stream adapter does not exist yet.
      - [ ] The server's head (and buffered prefix) with a borrowed body still goes as its
            own send before the body's gather: putting it in the gather needs the gather
            table without a second response buffer while the prefix is held (M3 review
            M3N-11).

      The original item:
      - `uring` uses `sendmsg`;
      - the native TCP stream appends them to its send queue in one call;
      - the simulator records the boundaries;
      - TLS (phase 10) frames them into records without first joining them.

      It needs three implementations and the contract suite (architectural rule), and a
      decision record, since it changes 0027's contract. First users:
      - the chunked borrowed writes of the server and the client (three sends become
        one);
      - the head with a borrowed body;
      - a buffered prefix with large caller content (the note's "does not fit" case).
- [x] **Pipelined client** (`http::pipelined_client`, `pipeline.hpp`; `http_pipeline_test`,
      `http_pipeline_interop` against Python's http.server and the vtr server; rows 53 to
      60 of `rfc9112.md`). Automatic retry is not offered (the caller retries with
      `retry_safe()`, rows 57 and 58). Several requests in flight on one connection:
      - A FIFO of writers waiting for send ownership. The owner holds it for its whole
        message, including asynchronous body writes.
      - Waiter-driven batching, with no timer. When a request finishes, its bytes are
        sent at once unless another writer is already waiting and the buffer is below
        its target. In that case ownership passes on and the next message is appended.
        `flush()` always sends.
      - Two send buffers: one is in flight while the next fills, with at most one send
        outstanding.
        - Both busy: the writer waits (backpressure). No unbounded buffer chain.
        - An in-flight lease is not touched until the stream releases it. For owned TCP
          writes that is on acknowledgement, later than the write's completion; the note's
          separate completion and release.
        - Header growth uses the writable buffer only, within `max_request_head`.
      - Byte positions:
        - serialized, submitted and completed positions over the plaintext stream;
        - `flush()` waits for the position at its call;
        - `wait_for_sent()` waits for the request's last byte;
        - a partial write advances only the bytes it confirmed.
      - A receive cursor in request order. It moves past a request only after its final
        response is consumed or drained.
      - Limits:
        - a bound on requests outstanding;
        - eligibility: no request is pipelined after a non-idempotent one until its
          final status arrives, and only idempotent requests are retried automatically
          (RFC 9112 9.3.1 and 9.3.2). The client's rows for these, and for RFC 9110
          10.1.1, go in the compliance matrices;
        - an unconsumed response is drained under a byte and time bound, or the
          connection is retired.
      - `Connection: close`, EOF, Upgrade or a failed write settles every waiter with an
        error. None is left suspended. A failed write does not show that the server
        did not process the request.
- [x] **Flush reservation** (`request::wait_for_flush_ready`; "the flush reservation waits
      for the send in flight...", "a canceled reservation wait reserves nothing"). An exclusive claim on the next send. It is granted once
      earlier sends have completed and is held with send ownership, so a caller can
      control or time exactly one submission; the batching never consumes it. It is
      released by the submission, `finish()`, cancellation or destruction. It promises
      a local send can start, not wire transmission.
- [x] **`Expect: 100-continue` and early final responses** in the pipelined client
      (`wait_continue`, `upload_stopped`; accepted, twice, refused, never, late, early 413;
      rows 37 to 42 of `rfc9110.md`). The sequential `client` still skips 1xx without
      offering Expect. In the client: the head is
      sent alone, then the client waits for 100 (bounded, then sends anyway, RFC 9110
      10.1.1). A final response during the upload stops it: the connection is closed,
      or the body is finished when the response allows. Upload and response reading
      overlap.
- [x] **Optional per-request timing** (`Clock` parameter, `request_timing`; sizes
      `static_assert`ed in `http_pipeline_test`, which builds with gcc and clang), chosen at compile time:
      - A `time::clock` parameter that defaults to `void`. The `void` form reads no
        clock and adds no fields (`[[no_unique_address]]` and `if constexpr`; the
        footprint `sizeof` check proves it on gcc and clang).
      - The note's twelve boundaries, from send requested to receive finished.
      - One clock reading per send stamps every request that the send covers. A partial
        completion stamps only the requests whose bytes it confirmed.
      - The time the parser sees a response is not labelled as its arrival.
      - Tests use the simulator's virtual clock.
- [x] **Tests** (`io::testing::scripted_stream`; `http_pipeline_test`, 26 cases;
      `http_pipeline_fuzz`; the simulated twin; mutations in
      `libraries/net/http/tests/pipeline_mutations.json`). A scripted test stream that holds, partly completes, fails and releases
      each write independently. The simulator has random partial writes only. The cases
      are the note's validation list:
      - a lone request is sent at once;
      - writers already queued fill one buffer, with no extra send or copy;
      - the second buffer fills while the first is in flight, and completion sends it at
        once;
      - borrowed memory is used until it is released;
      - backpressure stays within limits;
      - the reservation races with completions and cancellation;
      - watermarks;
      - partial writes across request boundaries, with their timestamps;
      - removing the last waiting writer leaves no bytes stranded;
      - a 1xx response, an early response, a cancellation or a failure does not assign a
        response to the wrong request.

      Plus a fuzz target over pipelined response streams, and a simulated twin against
      the vtr server.
- [ ] **Benchmark.** `http_pipeline_bench` (sequential; pipelined with one and with
      eight coroutines; sends per request checked) and `http_bench` (server sends per
      eight pipelined responses) landed; open:
      - [ ] numbers: not yet measured (the machine was shared with other builds);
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
- [x] **Server: pipelined responses batched by the same rule** (`server_stats::batched`;
      `http_test` "pipelined responses leave together when the next request is already
      here": three responses, one send, where there were three; `http_bench` checks one
      send per eight). When the next request is
      already complete in the connection buffer, the response is held (`write_option::
      none`, coalesced into the response buffer up to its size) and leaves with the
      next one's. The last response of a run flushes. `http_bench` sends per response,
      before and after.

Not adopted, by the note's own conditions:
- Ring and pooled buffer strategies, until measurements show double buffering falls
  short.
- A general request lifecycle observer.
- Arrival timestamps taken from the NIC: they belong to a transport capability, with
  phase 13's hardware timestamping.
