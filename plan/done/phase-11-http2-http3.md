# Phase 11: HTTP/2, QUIC, HTTP/3 (M5)

What hello-web (M5) needs of HTTP/2, QUIC and HTTP/3: HTTP/2's remainder, QUIC to
implemented, and HTTP/3 with QPACK after phase 11b's verdict. On 2026-12-17, when the
phases were aligned with the milestones, the rest moved: encrypted DNS to 11d (M7), the
benchmarks, single-protocol footprint checks, UDP offload and the gather-write gaps to
12h (M6), and the pool, WebSockets and BBR to 11e (M18). The HTTP/1.1 pipelining
section below keeps its analysis; its items are ticked, and its benchmark moved to 12h.

- [x] HTTP/2 with HPACK, flow control, stream limits and prioritization. It reuses the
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
        `http2_connection_fuzz`, `http2_hpack_fuzz`; a benchmark. (Its first numbers
        moved to 13k's "Measurements that need no board", 2026-12-14.)
  - [x] HTTP/2 over TLS: ALPN "h2" from the TLS library, then h2spec over TLS.
        (2026-12-12) `examples/https` builds `https_h2`: the server offers "h2" and
        "http/1.1" and serves an "h2" connection with `http2::serve_connection`
        (`https_app::serve`'s H2 parameter; the HTTP/1.1 build links no http2,
        `https_footprint_no_h2`); simulated twin `https_h2_sim` (clean and four lossy
        seeds); `https_h2_interop`: curl `--http2` (ALPN h2, three requests on one
        connection, a POST) and `--http1.1` against the same server, and h2spec 2.6.0
        `-t` 146/146 through a TLS 1.2-to-1.3 relay (h2spec's Go TLS stops at 1.2; the
        server is TLS 1.3 only). ALPN's matrix `rfc7301.md`.
  - [x] Streaming handlers on HTTP/2 (request bodies as they arrive, responses in pieces)
        and a whole-request deadline (README "Known hazards"). The handlers landed with
        12g (c): http's streaming kind, the pulling and the mixed kinds, bodies through at
        most `body_buffers` per stream, responses in pieces with trailers
        (`http2_streaming_test`, `http2_stream_interop`'s h2spec run). The deadline:
        `server_config::request_timeout`, from a request's HEADERS to its END_STREAM,
        with no default (zero: none, as INTENT.md's limits); past it a buffered body is
        answered 408 and its stream ended (RST_STREAM NO_ERROR), a pulled body fails its
        reader (408 before the head), counted in `request_timeouts`, the connection's
        other streams going on. It bounds the connection's read even while a handler runs.
        HTTP/1.1 has the same bound as two absolute deadlines, `head_timeout` and
        `body_timeout` (with defaults); the web hosts set HTTP/2's to their sum
        (`h1_h2::configure`), the reason in hello-web's README. Ten `http2_streaming_test`
        cases (a body trickled in before each `read_timeout` for the buffered, streaming
        and mixed kinds beside streams answered as usual; a silent one before
        `read_timeout`; two requests each at its own deadline; a body ended in time with
        its handler running past it; none unset; a stale deadline not ending the
        connection; `valid()`), one `hello_web_events_h2_twin` case; nine mutations
        killed, one defensive survivor. hello_web for the batch so far (kvm-x86_64,
        against main): .text +320 (`expire_requests` 211, `start_deadline` 91, `run`
        -285 with `stop_handlers` out of line); qemu-aarch64 .text +0 (symbols +348);
        hello_minimal +0 on both.
        - [x] A response held back by its stream's or the connection's window has a
          deadline: `server_config::window_timeout` (none by default, as
          `request_timeout`), a stall bound that each DATA frame of the stream restarts,
          past it RST_STREAM CANCEL, a streaming handler stopped, buffers back, counted
          in `window_timeouts`; the web hosts set it to HTTP/1.1's `write_timeout`. Eight
          `http2_window_test` cases, twelve mutations; survey row 68 covered. The README
          names what is left: "A slow reader of a response is bounded per window update
          only", as HTTP/1.1's per-buffer bound.
  - [x] `http2` has `http3`'s checks: a request's TE `trailers` in any case (RFC 9110
        10.1.4), and `:scheme` and `:authority` against RFC 3986 3.1 and 3.2
        (`detail::scheme_syntax`, `detail::authority_syntax`, `equal_any_case` in
        `http2/detail/fields.hpp`, mirrored from `http3`'s, each file naming the other:
        the lead's choice, 2026-12-25, over moving them into `http`, which would add a
        public header and two components to gate). `http2_connection_test` "h2 requests:
        malformed requests are stream errors (8.1.1, 8.2, 8.3)" (eight rows), its twins
        in "h2 requests: TE's trailers in any case, and every character RFC 3986 lets a
        :scheme or :authority hold, are accepted", and "h2 requests: a percent-encoded
        octet cut off by an authority's end is refused".
    - [x] An http or https `:path` that is neither path-absolute nor "*" is malformed in
          `http2` too, and both compare Host with `:authority` after RFC 3986 6.2's
          normalization (RFC 9113 8.3.1): the host in any case, percent-encoded unreserved
          octets decoded, the port without leading zeros and the scheme's default the same
          as none, userinfo in its case (http's `detail::same_authority`, one copy for
          both). `http2_edges_test` "h2 requests: Host and :authority are
          compared after RFC 3986 6.2's normalization, and an http or https :path is
          path-absolute or *" and its twin in `http3_streams_test`. Matrix rfc9113 #57 and
          #58, rfc9114 #16.
  - [x] Adversarial review (fresh session), 2026-12-26: `plan/reviews/2026-12-26-http2.md`,
        with its repro cases in `2026-12-26-http2.patch`. The library stays `partial`
        until H2R-1 to H2R-3 are fixed. The matrix rows the report names (rfc9113 #14 and
        #67, rfc7541 #5 and #8, and 9.1's SHOULD under #64) change with the fixes.
    - [x] H2R-1: the owed-answer bounds count answers the peer has not read: at a bound
          `receive()` stops before the next frame (`control_due`, once per write), and the
          server's loop and the client's `exchange` write the answers, flushing when full,
          before reading on. The report's two repros pass; `http2_adapter_test` "h2 twin:
          one write of 200 PINGs and 100 uploads, past every owed-answer bound, ..." and
          "h2 client: a server's PINGs and SETTINGS in one write past their bounds are
          each answered, ..."; `http2_edges_test` "h2 abuse: receive stops before the
          frame past an owed answer's bound, once"; the CVE-2023-44487 and CVE-2025-8671
          cases and the core's flood cases (a caller that never writes) still end the
          connection. Matrix rfc9113 #67.
    - [x] H2R-2: the decoder's dynamic table grows from the heap (`storage_view::memory`,
          the general heap by default) as the peer fills it, up to `header_table_size`; a
          refused growth is COMPRESSION_ERROR, counted in `table_refusals`. The decoder
          storage and its two checks (under 4096, too few slots) went with the fixed
          storage. The report's repro passes ("h2 hpack: a peer that fills a
          header_table_size past 4096, ..."); four `http2_hpack_test` and
          `http2_edges_test` cases on growth, refusal and the decode buffer's overflow.
          Matrix rfc7541 #5, #8.
    - [x] H2R-3: the resets we sent are a ring in `connection_storage` of the stream
          table's size plus `resets_owed_bound` (which also holds the owed RST_STREAM
          frames), checked at construction; frames in flight on any stream the peer may
          still count as open are ignored. The report's repro (40 streams) passes, and
          "h2 streams: a stream we reset is remembered until streams + resets_owed_bound
          later resets, then its DATA is STREAM_CLOSED". Matrix rfc9113 #14.
    - [x] H2R-4: 431, 413 and 503 answers to a request still arriving make room first:
          the server's room check covers every HEADERS and DATA event, not only those
          that end a request. "h2 answers: 431s to requests still arriving, after heads
          that nearly filled the output, are each answered, not reset" (8 of 96 reset
          INTERNAL_ERROR before the fix).
    - [x] H2R-5: `max_request_buffers` is stated as what it is, a bound on buffered
          bodies; a pulled body holds at most `body_buffers + 1` pool buffers, a
          connection's pulled bodies at most its concurrent streams' worth, and the pool
          is shared first come, first served, each refusal at once (server.hpp, README,
          USAGE.md). "h2 streaming: unread bodies on several streams hold at most their
          windows' buffers each, and max_request_buffers refuses none". No buffer-count
          limit added (pools do not limit; the owner, 2026-12-15).
    - [x] H2R-6: a raised `initial_window_size` applies to incoming DATA from when our
          SETTINGS is sent, a lowered one at the ACK. "h2 settings: a stream window we
          raise takes DATA under it from when it is sent". Matrix rfc9113 #34.
    - [x] H2R-7: a server's graceful stop sends a GOAWAY of 2^31-1 and a PING, then the
          final one at the PING's ACK (at most `linger` once stopping, or at a second
          `shutdown()`); a stream opened in between is refused (REFUSED_STREAM,
          `refused_stopping`), since its handler would be stopped. "h2 goaway: a graceful
          shutdown finishes open streams and refuses new ones"; "h2 stop: a stream in
          flight at the server's stop is refused, retryable, and the connection closes at
          the PING's ACK"; "h2 stop: a client that never acknowledges the PING gets the
          final GOAWAY after linger". Matrix rfc9113 #69. The report's six wrong comments
          and README lines are corrected (with H2R-1, H2R-2, H2R-3 and H2R-5).
    - [x] `same_authority` and `same_normalized` (Host against `:authority` after RFC 3986
          6.2), which http2 and http3 each held in `detail/fields.hpp` (1,335 and 687
          bytes each in hello_web on kvm-x86_64), are one copy in `http`:
          `http::detail::same_authority` in `parser.hpp`, its body in `src/authority.cpp`.
          The two copies were the same code, so no difference needed a case. hello_web's
          .text 1,430,289 -> 1,427,665 (-2,624) on kvm-x86_64; hello_minimal and
          web_app_uefi +0. `http_date_test` "http: Host and :authority name one entity
          after RFC 3986 6.2's normalization", 13 mutants killed; both callers' cases
          stay.
    - [x] `http2/include/vtr/http2/detail/server_impl.hpp` was at the 1,000-line file
          limit: split as a move along its seams, the loop (with its reads, writes, stop
          and GOAWAY, 343 lines) left in it, the stream events and the handler's call in
          `detail/server_dispatch.hpp`, `serve` and its admission in
          `detail/server_serve.hpp`.
- [x] Prepared header sets for HTTP/2 and HTTP/3 (phase 7 concept): with the dynamic table
      off, headers are pre-encoded (static-table indices, literals, Huffman) at compile
      time into HPACK and QPACK field-section images, ready to frame. HPACK landed; the
      QPACK images moved to phase 12h's "HTTP and routing" (the lead, 2026-12-24).
  - [x] HPACK images (`vtr/http2/prepared.hpp`): compile time and `prepare_into`, refused
        fields refused at compile time (`http2_prepared_refused_*`), used by
        `http2::response::use`.
- [x] Write options on QUIC streams: `flush_and_shutdown_write` sets FIN on the last
      STREAM frame, and buffered stream data is coalesced into as few packets as fit.
      (`quic_connection_test` "quic write options: ...")
- [x] `quic`: transport, streams, recovery, congestion control, migration. Decision 0063:
      a sans-I/O `quic` library over caller storage; TLS behind a narrow interface.
  - [x] Packet protection (RFC 9001): RFC 9001 Appendix A byte for byte (A.1 to A.5),
        three suites, header protection, Retry integrity, key update, AEAD limits; matrix
        `rfc9001.md` (its TLS rows are met with the TLS adapter, below).
  - [x] Transport (RFC 9000, 8999): codecs, connection IDs, streams and flow control,
        the state machines, idle timeout, closing and draining, stateless reset, Version
        Negotiation, Retry, path validation and migration (the previous path validated
        after an apparent migration, 9.3.3), anti-amplification, CONNECTION_REFUSED for
        a refused client, a keep-alive PING (`connection::ping()`); every nameable peer
        misbehaviour answered with its error (`quic_misbehaviour_test`). Every
        `rfc9000.md` row is met or not offered with a test cited: blocked frames,
        Retire Prior To's frames, PATH_* datagram size and 3x, the 9.4 reset, closing
        repeats, max_ack_delay timing and NO_VIABLE_PATH in `quic_streams_test`,
        `quic_paths_test` and `quic_timing_test`.
  - [x] Recovery and congestion control (RFC 9002): RTT, loss detection, PTO, NewReno,
        persistent congestion; matrix `rfc9002.md`. CUBIC not offered (tcp's is not
        shareable, decision 0063). A time-threshold loss, the PTO reset rules and the
        client's anti-deadlock probe are tested in the connection (`quic_timing_test`,
        `quic_handshake_test`; rows 6, 10 met).
    - [x] Row 8: no 1-RTT PTO before the handshake is confirmed, tested: a client whose
          HANDSHAKE_DONE is lost probes with Handshake packets alone, each PTO from its
          last, though its 1-RTT data went first (once the Finished has been sent again,
          a 1-RTT PTO would come earlier); after one 1-RTT datagram confirms it, new data
          gets a 1-RTT PTO ("quic handshake: no 1-RTT PTO before the handshake is
          confirmed, one after (RFC 9002 6.2.1)"). Both guards' mutants killed
          (`set_loss_timer`'s and `on_loss_timer`'s).
    - [x] Row 2: ACK-only packets' send times are kept now (`connection_memory::ack_only`,
          a ring per level as long as its sent-packet records, 16 bytes an entry; filled
          only while something ack-eliciting is in flight, emptied up to each new largest
          acknowledged), so an ACK whose largest is ACK-only gives RFC 9002 5.1's sample
          (two `quic_timing_test` cases, ten mutations killed). Left: an ACK naming one
          with more ACK-only packets sent behind it than the ring holds gives no sample,
          counted in `missed_rtt_samples` (README, Known hazards). Closing it needs a ring
          that grows (pages from the connection's provider) or a bound proven from the ACK
          rate; the fixed ring adds 1,696 bytes to a
          `connection_storage<16, 8192, 4096, 64>` slot with its connection. Closed
          without the change (the lead, 2026-12-27, after the intent review): quic has no
          page provider (`connection_memory` spans caller storage, decision 0063), and no
          limit from the work bounds a growing ring. Entries live while something
          ack-eliciting is in flight, and a peer that sends without acknowledging keeps
          that so. A ring as long as the sent records is today's ring, and one that grows
          is growth the peer drives. What is lost is one RTT sample, counted, and the next
          ACK gives one. The alternative was a page interface in quic with a configured
          limit, a design change for one sample. The README's hazard stays.
  - [x] The real TLS 1.3 adapter: `libraries/security/tls`'s handshake behind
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
        `plan/reviews/2026-12-12-p11-tls-quic-h2.md`; its fixes below. Ticked (the lead,
        2026-12-24): landed as recorded here, nothing left.
  - [x] Fixes for the TLS/QUIC/h2 review (`plan/reviews/2026-12-12-p11-tls-quic-h2.md`),
        each with a test that fails without it (`tools/mutate.py`); decision 0075
        amendment 1 (proposed). Ticked (the lead, 2026-12-24): P11T-1 to P11T-20 are
        all ticked.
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
    - [x] P11T-12: `quic_hq` generates a `GET /N` answer as it writes it (a request holds
      its line and greeting only), a stream past the eight request slots is refused with
      STOP_SENDING and RESET_STREAM, and `max_streams_bidi` is the slot count. The
      refusal is tested by `quic_hq_runs`: its self-test's server raises its stream limit
      one past the slots and a crowd client opens that many, each request left open; the
      extra stream is reset and stopped with the refused code and the others answered (2
      mutations killed, `libraries/net/quic/tests/mutations.json`).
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
- [x] HTTP/3 with QPACK. It and the pool (phase 11e since 2026-12-17) start after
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
    - [x] Trailers both ways in `http`'s shape (decision 0125 amendment 1, proposed): a
          request's checked (RFC 9114 4.2, a pseudo-header field 4.3: H3_MESSAGE_ERROR;
          431 past the section limit; 503 on memory refused) and given as the head's
          `trailers()` (a pulled body's reader once it ended); `respond_trailers` and a
          streaming handler's `add_trailer` send a response's as its last HEADERS frame.
          `rfc9114.md` rows 41, 44 to 46; tests in `http3_connection_test`,
          `http3_steps_test`, `http3_pulled_test`, `http3_server_test`; 15 mutations
          killed (`libraries/net/http3/tests/mutations.json`).
      - [x] `http3_server_fuzz` reaches the server connection's trailer path: its seeds
            `post-trailers-answered-in-steps` and `pulled-body-with-trailers` send a
            request's trailers and answer with `respond_trailers`.
      - [x] Not offered: trailers on a buffered or awaited response (`http::response` has
            no `add_trailer` in any version). Closed without the change (the lead,
            2026-12-24): a stated boundary, listed under "Not supported" in
            `libraries/net/http3/README.md` (line 147); a streaming response carries
            trailers. The alternative was `add_trailer` on `http::response`, a change to
            http's response type in every version.
  - [x] `web::h3{}`: the same handler object over HTTP/3 (decision 0125 item 8) on every
        host (`web_host::h3_service`, `h3_side`; each host's `host_h3.hpp`),
        `http3::server` over `quic::driver` with `http`'s buffered, awaited, streaming,
        pulling and mixed kinds (`http3_server_test`, 15 cases), and the hello-web twin
        over it (`hello_web_h3_twin`, 6 cases).
    - [x] Responses in steps: `respond_head`, `respond_data` and `release`, each refusing
          without changing state; every http3 write flushes.
    - [x] hello.cpp selects `web::h3{}`, so `hello_web` requires it
          (`hello_web_footprint_h3`); `hello_minimal_footprint_no_h3` and
          `hello_web_footprint_given_credentials` forbid `vtr::http3::`, `vtr::qpack::`,
          `vtr::quic::` and the host's side in programs without it (an option with its
          gates, not a variant macro). hello_minimal and hello_web_events are +0 bytes
          against the merge base (kvm-x86_64, qemu-aarch64, linux-gcc; hello_web_events
          on linux-clang too).
    - [x] The twin runs quic's `driver` over the simulated stack's UDP sockets
          (`net::legacy::udp_socket`), no new driver needed.
    - [x] One `tls::server` instance for TCP and QUIC (decision 0217): with `web::h3` the
          HTTPS part and QUIC's `tls_server_session` both run over
          `tls::with_quic_option<P>`, a connection QUIC's once `set_quic()` gives it a
          handler (`over_quic()`). HTTP/3 had grown hello_web by .text 262,400 and
          .rodata 11,348 on kvm-x86_64 (219,136 and 10,976 on qemu-aarch64), with a second
          `tls::server<with_quic<P>, Signer>` in it. Against 53cb8b8a2: hello_web on
          kvm-x86_64 .text -66,944, .rodata +368 (`finish` -12,141, `answer` -10,427,
          -6,705 and -6,414, `derive_handshake_secrets` -6,547, `send_ticket` -6,015,
          `choose_psk` -3,676); on qemu-aarch64 .text -51,200, .rodata +376 (`finish`
          -9,440, `answer` -6,084, -5,748 and -5,120, `send_ticket` -4,772);
          hello_web_events (kvm-x86_64, linux-gcc) and hello_minimal (kvm-x86_64) +0.
          `tls_connection_option_test` (39 cases) and `tls_quic_option_test` (25) run
          both suites with every server over the option; `quic_tls_test` a handshake
          through it.
      - [x] Measured: with `web::h3`, each TCP TLS connection carries 32 bytes of QUIC
            state and tests a handler pointer in each `receive`, `write`, `update_key` and
            `close` (decision 0217), within 1% of the plain provider on the record path
            (below). 0217 was to be accepted only once a `tls_stream_bench` case shows the
            record path of `with_quic_option` within noise of the plain provider (its
            "Acceptance condition", decided by Claude under the owner's 2026-12-22
            delegation); if slower, typed stream and QUIC handles make the record path
            test nothing first. Claude's reading: the 32 bytes could then go behind a
            pointer (8) or through `provide()` and `start()`.
        - [x] The `tls_stream_bench` cases: "tls-stream record path: server receives
              (writes) 16 KiB (256 B), P" and the same with `with_quic_option<P>`, a
              server over each provider and a plain client; built on linux-gcc and
              linux-clang, `tls_stream_bench_smoke` passing on both.
        - [x] The numbers (2026-12-23, ed58edc2a under `tools/perf/lock.py`, clang
              20.1.2, i7-4810MQ pinned to CPU 2, median of 9, load 0.73 to 0.86), ns/op,
              `P` then `with_quic_option<P>`: receives 16 KiB 1,750,603 and 1,748,069;
              writes 16 KiB 1,758,116 and 1,741,543; receives 256 B 40,327 and 40,293;
              writes 256 B 40,220 and 40,099. Every pair within 1%, the option never the
              slower: 0217 is accepted.
      - [x] quic_hq (QUIC only, `with_quic<P>`) grows .text by 16 bytes on linux-clang:
            the QUIC ClientHello checks moved into `server::check_quic_hello`, which that
            build does not inline (+101 there, `on_client_hello` -91). Closed without the
            change (the lead, 2026-12-24): a measurement note, 16 bytes of one compiler's
            inlining choice in an interop tool, not on hello-web's path and not a
            defect. The alternative was forcing the check inline, which ties the
            function's shape to one compiler.
    - [x] Request bodies over HTTP/3 stream to the pulled kinds (pulling, streaming,
          mixed): `http3::config::offer_heads` offers a request at its head and
          `server_connection::read_body` takes DATA from QUIC as the reader asks, so the
          stream's credit is extended only by what it reads; a reader that stops holds the
          client back. The buffered and awaited kinds (and a mixed handler's requests it
          does not stream, through `gather`) keep the gathered body up to `max_body`
          (413). A pulled body past `max_body` is answered 413, one that stops arriving for
          `read_timeout` 408, an answer before the body's end refuses the rest with
          STOP_SENDING H3_NO_ERROR; the web host passes its `max_body` and `body_timeout`.
          `http3_pulled_test` (11 cases), `http3_server_test` (7 new cases),
          `hello_web_h3_twin` (a POST past the stream's window, one past `max_body`).
          hello_web against item 2's commit: kvm-x86_64 .text +3,952, .rodata +4,640,
          .data +32 (largest: `body_reader::read`'s resume +1,126, `pull` +415,
          `run_streamed` +377, `read_body` +325); qemu-aarch64 .text +4,096, .rodata
          +4,592, .data +24.
    - [x] `/metrics` counts HTTP/3's answers in a `requests.http3` row, its refusals as
          that row's `bad_requests` (`http3::server_stats::protocol_answers`), and the
          service's counters in an `h3` object (connections, refused connections and
          requests, slot refusals, datagrams without a buffer); the dashboard's panel
          renders both as it does every object; the UEFI boot report's worst case adds
          `HTTP/3 N KiB` (the QUIC connection slots) with web::h3 alone (decision 0116
          amendment A6, proposed). `hello_web_h3_twin` (a new case), `hello_web_twin`'s
          `/metrics` cases over HTTP/1.1 and HTTP/2. With item 1, hello_web against the
          merge base: kvm-x86_64 .text +1,904, .rodata +80, .data +48; qemu-aarch64 .text
          +0, .rodata +112, .data +168; hello_minimal and hello_web_events +0 (kvm-x86_64;
          hello_web_events on linux-gcc too).
    - [x] A handler task's frame refused (`no_frame`) is tested: `http3::server` takes its
          tasks' frames from a fourth template argument, `Frames` (the default pool unless
          named), and `http3_server_test` refuses one through `testing::counting_frames`
          (503 at once, the response buffer back, the next request served). The server
          template is built on every freestanding preset, qemu-cortex-m and qemu-riscv32
          included (`vtr_freestanding_probe`, `tests/freestanding/http3_probe.cpp`). The
          datagram driver's and `serve`'s frames stay the default pool's.
    - [x] `quic::driver` answers an empty datagram pool at once (decision 0124): a send
          stays with its connection, an arriving datagram is received into the driver's
          one reserve buffer and dropped, a send the socket refuses with `no_buffer_space`
          is dropped, each counted in `driver_stats::no_buffer`; the driver suspends on the
          next receive, not a timer, and with no buffer at all on its connections' timer
          (`quic_adapter_test`, 3 cases, linux-asan too). hello_web on kvm-x86_64: .text
          +624, .rodata -16 (`driver::wait` +732, `send_all` -378).
  - [x] Alt-Svc advertisement from the HTTP/1.1 and HTTP/2 servers (decision 0108 item 17;
        `web_host::alt_svc`, `announced_handler` through `http::fielded_handler`): TCP 443
        `h3=":443"; ma=86400`, port 80 every TLS alternative, nothing over HTTP/3, nothing
        when HTTP/3's slots were refused (`hello_web_h3_twin`, `hello_web_linux`,
        `hello_web_qemu`).
    - [x] A host with `web::h2` and no `web::h3` announces `h2=":PORT"; ma=86400` on port
          80 and nothing on HTTPS (`web_host::h2_alt_svc`, `serve_announcing_h2`, on every
          host); `hello_web_events_h2` (tests/events_app.cpp with `HELLO_EVENTS_H2`) and
          `hello_web_events_h2_twin` (2 cases). hello_web_events, which has neither, is
          +0 bytes (kvm-x86_64, linux-gcc).
  - [x] Interop with curl and aioquic, and h3spec (decision 0125 item 12; aioquic is
        decision 0063's development test input): all three run; h3spec's findings are open
        below.
    - [x] aioquic 1.9.3 (`examples/hello-web/tests/h3_client.py`) fetches `/`, an item, a
          404, `/metrics` and the dashboard over HTTP/3 from `hello_web_linux` (127.0.0.1
          and ::1) and `hello_web_qemu` (kvm-x86_64 and qemu-aarch64), pinning the key, and
          follows Alt-Svc from curl's HTTP/2 answer.
    - [x] curl 8.24.0 over ngtcp2 1.27.0, nghttp3 1.20.0 and OpenSSL 3.5.10 (decision
          0222; `tools/interop/fetch-curl-h3.sh` builds it in `~/.local/opt/curl-8.24.0`
          from digest-checked release archives, about five minutes) GETs `/`, an item and a
          404 over HTTP/3 alone from `hello_web_linux` (127.0.0.1 and ::1), pinning the key,
          on one connection each, and follows Alt-Svc from TCP to HTTP/3 itself
          (`h3_fetch.check_curl`; exit 77 without the build).
    - [x] h3spec 0.1.15 (decision 0220; `tools/interop/fetch-h3spec.sh`, pinned by
          digest) runs as `quic_h3spec` (its QUIC group against `quic_hq`),
          `hello_web_h3spec_quic` and `hello_web_h3spec_http3` (hello_web in a network
          namespace), each a few seconds, through `tools/interop/h3spec.py`. Fixed with a
          test of our own: a closing connection's slot now goes to a new client while a
          `closed_connection` record answers for it (RFC 9000 10.2.1;
          `quic_endpoint_test`), and a request without an authority is malformed (RFC
          9114 4.3.1; `http3_connection_test`); the Linux host takes `--h3-connections N`.
          The QUIC group: 42 passed, 1 finding, 1 pending; the HTTP/3 group: 40 passed, 2
          findings.
      - [x] Fixed, "MUST send unexpected_message TLS alert if KeyUpdate in Handshake is
            received [TLS 6]": a KeyUpdate is a connection error 0x010a (RFC 9001 6) at
            every level: Initial and Handshake as the next message, after the message that
            moves TLS to the next level (where other unread bytes stay 4.1.3's
            PROTOCOL_VIOLATION), at a level TLS has left, and at 1-RTT as before
            (`tls_quic_test`, "a KeyUpdate at Initial and Handshake is unexpected_message,
            never PROTOCOL_VIOLATION"; 2 mutations killed, `quic_mutations.json`). The
            entry is gone from `tools/interop/h3spec.py`'s list; `quic_h3spec`: 43 passed,
            0 failed, 1 pending.
      - [x] Finding, "treats a repeated setting identifier as an error whatever its value
            [HTTP/3 7.2.4]": vtr refuses a repeated known identifier and ignores an
            unknown one repeated; RFC 9114 7.2.4 makes the receiver's check a MAY.
            Claude's reading: RFC-backed, expected in the driver. Closed without the
            change (the lead, 2026-12-24): a MAY the code chose otherwise, listed with
            its reason in `tools/interop/h3spec.py`'s `FINDINGS` (lines 42 to 45), which
            meets GAP-36 by listing. The alternative was refusing every repeated
            identifier, which 7.2.4.1 does not ask of unknown settings.
      - [x] Finding, "MUST NOT buffer an over-long frame on a control stream [HTTP/3
            7.1]": vtr sends H3_FRAME_ERROR for the GOAWAY whose length is 1 GiB, as RFC
            9114 7.1 asks of a payload with bytes after its fields; h3spec wants
            H3_EXCESSIVE_LOAD (10.5, a MAY). Claude's reading: RFC-backed, expected in
            the driver. Closed without the change (the lead, 2026-12-24): 7.1's MUST is
            met and nothing is buffered; listed in `tools/interop/h3spec.py`'s
            `FINDINGS` (lines 46 to 50). The alternative was H3_EXCESSIVE_LOAD, a MAY
            that would answer 7.1's invalid size with another code.
      - [x] Pending, "MUST send PROTOCOL_VIOLATION if CRYPTO in 0-RTT is received [TLS
            8.3]": vtr accepts no 0-RTT, so h3spec cannot send it. Closed without the
            change (the lead, 2026-12-24): not applicable, 0-RTT is not offered
            (`libraries/net/quic/README.md`, "Not supported", line 140). The
            alternative was 0-RTT itself, a feature outside M5.
      - [x] A refused QUIC connection (every slot live, or refused by the TLS factory)
            gets an Initial with CONNECTION_CLOSE and CONNECTION_REFUSED (RFC 9000
            5.2.2), unpadded, so within 3x (`endpoint::refusal`; `quic_endpoint_test`,
            "a refused client gets CONNECTION_REFUSED in an Initial, within 3x
            (5.2.2)"; matrix `rfc9000.md` row 18a). An endpoint that never fills its
            slots links it but never runs it: hello_web's .text grew 2368 bytes on
            kvm-x86_64 and 2048 on qemu-aarch64 for the batch, `endpoint::refusal`
            1799 and 1312 of them; hello_minimal and web_app_uefi +0.
  - [x] Adversarial review (fresh session) of `field-coding`, `qpack` and `http3`,
        2026-12-26: `plan/reviews/2026-12-26-field-coding-qpack-http3.md`, repro cases in
        its `.patch`. FQ3-1 to FQ3-4 are fixed, with RFC 9204 rows #1 and #9.
    - [x] FQ3-1: a HEAD, or a 1xx, 204 or 304, whose buffered or awaited handler writes a
          body is its head alone: `server::answer` ends when the head ended the stream
          (`response_ended`, respond_head's predicate, which names http2's as its mirror).
          The report's repro passes (`http3_server_test` "a HEAD answered by a handler
          that writes a body, and a 304 with one, ...").
    - [x] FQ3-2: every path that stops reading a request stream or drops its record
          before its end or its sections' decoding writes one Stream Cancellation
          (`server_connection::abandon_reading`, from `remove`, `maybe_retire`,
          `stream_error`, `answer_here`, `on_peer_reset` and the STOP_SENDING event), a
          section seen or not; none with a table capacity of 0. The report's repro passes;
          `http3_blocked_test` "a request answered before its end was read cancels its
          stream; one read whole does not". Matrix rfc9204 #9; `decoder.hpp`'s and the
          qpack README's wording.
    - [x] FQ3-3: the peer's STOP_SENDING on a request in its headers or body drops a
          section waiting on QPACK (abandon_reading), so its decoding never offers the
          request; the rest of the input is read and dropped and the record goes at its
          end. The report's repro and its twin pass.
    - [x] FQ3-4: the QPACK encoder evicts only entries below the Known Received Count and
          unpinned (RFC 9204 2.1.1). The report's repro passes. Matrix rfc9204 #1.
    - [x] FQ3-5: every exit from a blocked record clears `blocked` (abandon_reading), and
          a blocked section is decoded again only with its inserts in, its scratch taken
          after that: a refused scratch answers 503 with the slot given back.
          `http3_blocked_test` "a blocked head refused its decode scratch is answered, its
          blocked slot given back".
    - [x] FQ3-6: `respond` and `respond_head` take a final status (200 to 599) and panic
          on any other, a 1xx and one past 999 included, so neither ends a stream after an
          interim head nor writes a status cut. `http3_steps_test` "http3 steps: respond
          and respond_head panic on a status outside 200 to 599, a 1xx included, and
          answer 200 and 599". Matrix rfc9114 #50; the README's Not supported names
          interim responses from the caller.
    - [x] FQ3-7: the QPACK decoder reports each kept line's never-indexed bit where the
          caller gives room (`decode_output::never_indexed`, caller storage, empty by
          default), false for an indexed line, so an intermediary can forward it as a
          literal (RFC 9204 4.5.4). `qpack_test` "qpack decoder: each literal form's
          never-indexed bit is reported, an indexed line's as false, and only where the
          caller gave room". Matrix rfc9204 #30. `http3` terminates requests and does not
          ask for it.
    - [x] FQ3-8: a blocked stream is decoded again only once the decoder's insert count
          reached its Required Insert Count (kept in its record, read from the prefix by
          `qpack::decoder::required_insert_count` before any scratch is taken), so one
          scratch serves each section's one decoding. `http3_blocked_test` "a blocked
          section takes no decode scratch until its inserts arrived". The report's wrong
          comments (`respond_data`'s "drops the bytes", `decoder.hpp`'s "with a section
          unread", rfc9204 #1 and #9) are corrected.
  - [x] `http3::server`'s 503 for a request refused at its start releases the request's
        record and arena when that 503 cannot be sent (found by the usage guide's reader,
        2026-12-25; the README hazard is removed). `server::refuse_unserved`
        (`detail/server_impl.hpp`) releases the request after the refusal, for the four
        refusals no run owns: a refused run record, an empty response pool (awaited and
        buffered) and a refused task frame; a 503 that went had released it already.
        `http3_server_bounds_test`, "a 503 that cannot be sent releases its request's
        record and arena": on one connection, after a first exchange, each take from the
        second request's decoding on is refused in turn (the run record and the 503's
        queue together), and after the stream's end the heap holds what it held before
        the request; the four sites' mutants killed (`tests/mutations.json`).
  - [x] `http3::server` answers a streaming handler's status outside 200 to 599 with a
        bare 500 and counts it in `invalid_status`, as `http` and `http2` do (found by the
        usage guide's second reader, 2026-12-25; the README hazard is removed):
        `response_stream::head()` (a write or flush first) and `end()` (nothing written)
        call `refuse_status` (`detail/server_stream.hpp`), whose writes then fail. Before,
        `/42` went out as 42, `/0` as a head without `:status`, `/100` as the final head,
        and a handler that wrote first had its stream reset. `http3_server_test`, "a
        streaming handler's status outside 200 to 599 is answered 500": the guide's probe
        (`/42`, `/0`, `/100`) with 199 and 600, the two written forms, and 200 and 599
        served as set, none reset; the three mutants killed (`tests/mutations.json`).
  - [x] A client that takes a little of a response every few seconds holds its slot for
        as long as it likes, and one address can hold every slot (the guide's sceptic,
        2026-12-25; a README hazard; filed by the lead, also a 12m friction). Landed:
        `server_config::stall_timeout` (no default; the web hosts set it to HTTP/1.1's
        `write_timeout`, as HTTP/2's `window_timeout`), a response whose queued octets
        QUIC takes none of for that long reset with H3_REQUEST_CANCELLED and counted
        (`stall_timeouts`), each octet taken restarting it (a bound between writes, as
        nginx's `send_timeout`, chosen over a bound on the response's whole time, which
        would cut a long download); and `max_connections_per_address` (no default), a
        connection one past it from one address closed at its handshake's end with
        H3_EXCESSIVE_LOAD and counted (`address_refusals`). Only connections whose
        handshake completed count (RFC 9000 8.1: the address is then validated);
        counting at the endpoint on Retry-validated Initials, the alternative, would
        refuse earlier but needs quic's endpoint to know the application's limit.
        `http3_server_bounds_test`: "reset at its stall deadline", "never cut by the
        stall deadline", "valid refuses a negative stall deadline", "past its address's
        limit is closed at its handshake", "does not count while its handler ends",
        "a handshake never completed does not count against its address". The README
        hazard narrows to many addresses that each keep taking.
    - [x] A bound on a connection no request uses, and what QUIC's own stream buffer
          holds of a response timed. Landed: `server_config::idle_timeout` (HTTP/2's and
          HTTP/1's name; off unless set, as the stall deadline and the per-address limit
          beside it, where HTTP/2's defaults to 30 s): a connection with no request open
          and everything sent on request streams acknowledged (`server_connection::idle`,
          over quic's new `streams_acknowledged(kind)`, so a response still in QUIC's
          buffer is a use; the control and QPACK streams are not asked about, so a peer
          that withholds their credit cannot keep a connection from idleness) gets a
          GOAWAY (`idle_closes`), then, unless its client closes it, a close (H3_NO_ERROR)
          one `idle_timeout` later: not at the GOAWAY's acknowledgment, since a client's
          application may still be reading what its QUIC stack acknowledged. The stall
          deadline counts what QUIC took and the client has not acknowledged, each octet
          acknowledged restarting it, an answered record kept until its response is
          acknowledged while it is set. No minimum rate: nginx has none and the owner gave
          no word for one (README Known hazards). Tests: `http3_server_bounds_test`'s "a
          response held in QUIC's stream buffer is reset at its stall deadline", "a
          connection no request uses, kept alive by PINGs, gets a GOAWAY at its idle
          deadline, then a close (H3_NO_ERROR)" (with a run whose client sends nothing,
          woken by the server's timer alone), "a request still arriving keeps its
          connection from the idle deadline", "a slow download, part of it in QUIC's
          stream buffer for longer than the idle deadline, is never cut by it", "valid
          refuses a negative idle deadline"; `quic_streams_test`'s "streams_acknowledged
          waits for every octet and FIN written on any stream of its kind, not for a
          reset one's nor one with nothing written".
      - [x] The stop's early close waits a closing period (three PTOs, RFC 9000 10.2's
            measure, quic's new `closing_period()`) after `answers_acknowledged()`, unless
            the client closes first, and never past `drain_timeout` (the lead's choice,
            2026-12-27). Alternatives: the early close as it was, which truncates for a
            client stack that drops unread data at CONNECTION_CLOSE; a whole
            `idle_timeout`, often off and then no value. Test: `http3_server_stop_test`'s
            "a stop's early close waits a closing period after the last answer is
            acknowledged, so a client reading behind its QUIC stack gets all of it" (the
            in-tree test client, which stops reading at CONNECTION_CLOSE, read every
            octet).
  - [x] A stop sends GOAWAY and drains the requests in flight (the guide, 2026-12-25; a
        README hazard; filed by the lead). Landed: serve's stop sends each connection a
        GOAWAY naming the first request stream not taken, a later request refused with
        H3_REQUEST_REJECTED and those taken going on (the handlers' stop now comes at the
        drain's end); a connection whose handshake ends after the stop is closed
        (H3_NO_ERROR); a connection left open is closed at `server_config::drain_timeout`
        (5 s; H3_NO_ERROR, `drain_closes`); serve returns once every QUIC slot has ended.
        `http3_server_stop_test` (10 cases); the README hazard is removed. RFC 9114 5.2,
        SHOULD: "Servers SHOULD send a GOAWAY frame when the closing of a connection is
        known in advance, even if the advance notice is small"; "Requests or pushes with
        the indicated identifier or greater are rejected ... by the sender of the GOAWAY";
        "Upon sending a GOAWAY frame, the endpoint SHOULD explicitly cancel ... any
        requests ... that have identifiers greater than or equal to the one indicated";
        "Once all accepted requests and pushes have been processed, the endpoint can
        permit the connection to become idle, or it MAY initiate an immediate closure";
        "An endpoint that completes a graceful shutdown SHOULD use the H3_NO_ERROR error
        code when closing the connection." No MUST binds the server's own shutdown (the
        MUSTs are on the identifiers: never greater than a previous GOAWAY's, and none new
        from the receiver).
    - [x] A connection its client keeps open after its last answer no longer holds the
          stop for all of `drain_timeout`: quic has `send_acknowledged(stream)` (Data
          Recvd or Reset Recvd, RFC 9000 3.1: only an acknowledgement reaches them, so no
          loss undoes it) and `unacknowledged(stream)`; http3's
          `server_connection::answers_acknowledged` is true once every request stream
          below the GOAWAY's ID is acknowledged and so is every octet of the control (the
          GOAWAY) and QPACK encoder streams, and the stop then closes the connection with
          H3_NO_ERROR (`acknowledged_closes`, RFC 9114 5.2). Never on `in_flight() == 0`;
          `drain_timeout`'s default unchanged. `quic_streams_test` "a stream whose first
          packet is declared lost by the ACK of its FIN is not acknowledged until that
          packet's data is" (in_flight() is 0 at that moment) and "a stream without its
          FIN is never acknowledged ..."; `http3_server_stop_test` "a stop closes a
          connection kept open after its last answer once the client has acknowledged its
          GOAWAY, not at the drain deadline" and "a stop's early close waits for every
          octet of a response sent over a lossy link" (10% loss, four seeds). Matrix
          rfc9114 #51.
    - [x] quic: `connection::close` starts its closing period at the driver's next turn
          (`send` or `on_timeout`, which bring the time; `next_timeout()` is due until
          then), not at the connection's last event, so a close after a quiet spell sends
          its CONNECTION_CLOSE. The driver's turn moving the clock was chosen over `close`
          taking `now`, which would change every caller. `quic_timing_test` "quic closing:
          a close after a quiet spell times its closing period from the driver's next
          turn, so its CONNECTION_CLOSE goes (10.2)" (seen failing on the old code), "quic
          closing: a close's closing period starts at the driver's first turn after it, a
          send or a timer"; the endpoint's record of a retired closing connection takes
          its end after its closing datagram (`quic_endpoint_test` "a closing
          connection's slot goes to a client; its record answers"). http3's workaround
          (`c.on_timeout(now)` before the close in `server::drain`) is gone;
          `http3_server_stop_test` "closes at its drain deadline" passes without it and
          fails with the old close.
    - [x] `quic_h3spec` failed some runs on linux-clang, at main as well (ten runs of a
          clean build: 3, 6, 0, 4, 0, 0, 0, 3, 5 and 0 failed cases), each failed case
          refused with CONNECTION_REFUSED. h3spec's QUIC group opens a connection for
          each of its 44 cases in under half a second, and each closes for three PTOs: at
          every refusal `quic_hq`'s four slots were closing and all 32 records of closed
          connections held. The endpoint answered its configured limit as designed; the
          test server's limit was short. `quic_hq` now keeps 64 records, so its slots and
          records hold all 44 at once (ten runs: 0 failed each). Chosen over freeing a
          record before its period ends, which RFC 9000 10.2 allows only to an endpoint
          that keeps late packets from being answered by other means.
- [x] Fuzz targets reach an open QUIC connection and the HTTP/3 server (WR-T7, M; from
      the whole-repository review, placed by the lead 2026-12-23, the first of its
      findings to take). `quic_connection_fuzz` (`libraries/net/quic/fuzz/
      connection_fuzz.cpp`) completes a handshake over quic's harness with the TLS double
      (`fake_tls`, whose secrets the target reads: real AEAD keys rather than a null
      AEAD), then seals the input's frames as 1-RTT packets (`seal_packet`, moved to
      `vtr/quic/testing/packets.hpp`) into the client or the server, key updates and wrong
      key phases included; 6 seeds. `http3_server_fuzz` (`libraries/net/http3/fuzz/
      http3_server_fuzz.cpp`) runs a server connection over the same harness and writes
      the input on the client's request, control, QPACK and other unidirectional streams,
      answering whole, in steps with trailers, reset or held; 6 seeds. quic's README's
      Untrusted input line names both.
  - [x] A boundary of the harness: a packet injected into the client makes it acknowledge
        packet numbers the server never sent, so the target drops the client's datagrams
        to the server from then on (else the server closes at once, RFC 9000 13.1), and
        drops the server's to the client throughout: neither side's own answers reach the
        other, only the input's packets do. Closed without the change (the lead,
        2026-12-24): the client's acknowledgement is correct and both sides' input paths
        are reached, so this is a boundary of the harness, now stated in
        `libraries/net/quic/README.md`'s Verification (the fuzz targets' line). The
        alternative was a harness that re-seals the client's answers with renumbered
        acknowledgements, which tests the harness more than quic.
- [x] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), each landing with its
      library:
  - the QUIC interop runner and h3spec;
  - the shared HPACK test cases (hpack-test-case is used already) and the QPACK
    interop files;
  - surveys of the tests of quiche, quinn, ngtcp2/nghttp3, msquic, quic-go, nghttp2 and
    h2o.
  - [x] RFC 9113's changes over RFC 7540, which h2spec (wired in `http2_interop`,
        `http2_stream_interop`, `https_h2_interop`) does not test, are rows of the HTTP/2
        survey below (Appendix B, 8.2 and 8.3; `research/protocols/test-suites.md`,
        sections 3 and 9).
  - [x] The behaviour surveys (GAP-35), 2026-12-24, each row with its RFC section, the
        projects that test it and our test, or the open status (the gaps below):
        `research/protocols/compliance/surveys/rfc9113.md` (HTTP/2 and HPACK: RFC 9113's
        changes, nghttp2, h2o; 152 rows, 122 covered, 25 open, 5 not supported),
        `surveys/rfc9000.md` (QUIC, RFC 9000 to 9002: quiche, quinn, ngtcp2, msquic,
        quic-go; 219 rows, 201 covered, 1 open, 17 not supported) and
        `surveys/rfc9114.md` (HTTP/3 and QPACK: nghttp3, quiche's h3, qifs, h3spec's
        case list; 159 rows, 112 covered, 37 open, 10 not supported).
    - [x] Test batch: the rows whose behaviour the code appeared to implement already (by
          grep, not yet by a test) each have a case or table entry now (the sub-items; the
          lead closed it, 2026-12-27), each a new case or table entry in an existing test,
          no library change expected; a failing one becomes a fix. The QUIC rows include
          the gaps the Transport and Recovery items' partial lines name, which close with
          them. `rfc9113.md` rows 12, 22, 36, 41, 53, 57, 74, 88, 89, 91, 93, 96, 97, 112,
          116, 120, 122, 129, 132, 138, 146 (`http2_connection_test`,
          `http2_adapter_test`); `rfc9114.md` rows 10, 11, 21, 23, 30, 31, 35, 43, 45, 50
          to 53, 61, 62, 70, 71, 79, 80, 83, 84, 101, 135, 139 (`http3_connection_test`)
          and 123, 132 (`qpack_test`); `rfc9000.md` rows 9, 16 to 18, 130, 131, 134, 137,
          143, 150, 157 (`misbehaviour_test.cpp`), 112, 117, 127, 139, 147 to 149, 151
          (flow control and stream bookkeeping), 35 to 38, 43, 52, 57, 58, 69, 70, 94,
          105, 119, 122 (handshake, Retry, Version Negotiation, key update), 25, 163 to
          166, 168, 169, 174, 178, 209, 217 (ACK and recovery timing, on the virtual
          clock) and 191, 197, 202 to 204 (migration).
      - [x] The `rfc9000.md` rows: each covered by a case of `quic_streams_test`,
            `quic_handshake_test`, `quic_paths_test`, `quic_timing_test`,
            `quic_codec_test` or `quic_misbehaviour_test` (cited in the survey), but 178
            (below). Six failed and were fixed: 137 (a reset or fully read stream's
            final size could change), 94 (a ClientHello that failed to build sent a
            CONNECTION_CLOSE), 119 (a server answered its client's stateless reset with
            one of its own), 204 (the previous path was not validated, RFC 9000 9.3.3),
            35 (the side that followed a key update could start one at once, RFC 9001
            6.1), and a repeated RESET_STREAM was told to the application twice. 149
            gives the credit back at the peer's RESET_STREAM, not at our STOP_SENDING;
            174 takes its sample from a kept ACK-only largest (`rfc9002.md` row 2, above,
            for one no longer kept); 166 is listed as not supported (13.2.4's "could").
      - [x] `rfc9000.md` row 178: covered with the Recovery item's row 8 case above.
      - [x] The `rfc9113.md` rows but 53: each covered by a case or table entry cited in
            the survey: 88, 89, 91, 93, 96, 112 rows of `http2_connection_test`'s
            malformed-request table, 116 and 122 of its response table, 97 a trailer
            case; 12, 22, 36, 41, 57, 74, 120, 132, 138, 146 in `http2_edges_test` (the
            connection test was at its 1,500-line limit), 129 in `http2_window_test` (an
            order of the server's writes). None failed; 22 mutations killed, one
            defensive survivor (a late response pseudo field refused twice).
      - [x] `rfc9113.md` row 53: a client out of stream IDs opens no more streams.
            `connection_test_access`, a friend the tests alone define, starts a client's
            IDs at 2^31-3: `http2_edges_test` "h2 client: out of stream IDs, a client
            opens no more streams on the connection" (2^31-3 and 2^31-1 open and are taken
            by a server, the next is `refused`). Two mutations killed.
      - [x] The `rfc9114.md` rows but 123 and 132: each covered by a case or table entry
            cited in the survey, in `http3_connection_test`'s 4.2 and 4.3.1 tables (61,
            62, 70, 71, 79, 80) and the new `http3_streams_test` (10, 11, 21, 23, 30, 31,
            35, 43, 45, 50 to 53, 83, 84, 101, 135, 139; the connection test was near its
            limit). One failed and was fixed: a reset untyped unidirectional stream (31),
            and a reset request stream nobody claimed, were never freed, so a peer that
            reset as many as the stream limit could open no more; `on_peer_reset` now
            reads the reset and resets an unclaimed request's sending side
            (H3_REQUEST_CANCELLED). Row 80: `parse_length` refuses 10^19 to 2^64 - 1
            too (19 digits at most), past any body a server takes.
      - [x] `rfc9114.md` rows 123 and 132: two `qpack_test` cases, a lowered capacity
            evicting one entry, two at once and all, and a literal with a post-base name
            reference with and without the N bit (`rfc9204.md` rows 28 and 29). Neither
            failed; four mutations killed.
    - [x] Built or listed in Not supported, each with its test (the sub-items):
          `rfc9113.md` 142 (resets the peer makes us send, CVE-2025-8671, do not spend
          `reset_budget`), 107 (`:path` "*" with a method other than OPTIONS is not
          refused), 109 (`:authority` with userinfo is not refused), 68 (a zero-window
          peer holding a response has no deadline: the README's Known hazards);
          `rfc9114.md` 59 (TE compared with case), 72, 73 (`:path` "*", `:scheme` and
          `:authority` checks), 76 (plain CONNECT is offered to the handler, while the RFC
          9114 matrix's row 15 says it is refused), 97 (the peer's
          SETTINGS_MAX_FIELD_SECTION_SIZE is not applied to responses), 32 (stream credit
          for refused or empty unidirectional streams), 140, 149 (decoder-stream output
          and held encoder inserts without flow credit); `rfc9000.md` 162 (skipped packet
          numbers against optimistic ACKs), 184 (spurious-loss undo, a MAY), 210
          (keep-alive PING: neither offered nor listed in the README's Not supported);
          `rfc9114.md` 14 (sending grease, a MAY), 24 (counting abusive frames, a 10.5
          MAY), 96 (1xx interim responses, neither offered nor listed): each built or
          listed in its README's Not supported.
      - [x] `rfc9113.md` 142: a server's stream error on a stream the peer opened whose
            response has not ended spends `reset_budget` as the peer's reset does
            (`stream_fail`); one on an answered or refused stream, and a client's, spend
            none (three `http2_connection_test` cases). 107 and 109: `:path` "*" with a
            method other than OPTIONS, and userinfo in an http, https or CONNECT
            `:authority`, are malformed (table rows and accepted twins). 68: the window
            deadline, `server_config::window_timeout` (the HTTP/2 item above).
      - [x] `rfc9000.md` 162 and 184 are listed in quic's README's Not supported (MAYs:
            an ACK of a packet never sent is still PROTOCOL_VIOLATION; the window stays
            reduced after a spurious loss); 210 is built as `connection::ping()`, driven
            by the application's timer ("quic idle: a keep-alive PING keeps a quiet
            connection open (10.1.2)"). The alternative, a config keep-alive interval,
            would put a timer and its field in every connection.
      - [x] `rfc9114.md` 59, 72, 73, 76 and 32 (the test rows' commit: TE compared
            without case; `:path` "*", `:scheme` and `:authority` syntax; plain CONNECT
            refused as the matrix's row 15 says; reset and refused streams' credit given
            back). 97: a response section past the peer's SETTINGS_MAX_FIELD_SECTION_SIZE
            is not sent, the call failing as a refused heap's (`oversized_sections`). 140:
            `config::decoder_backlog` (4096 octets) bounds the decoder stream's queue,
            past it H3_EXCESSIVE_LOAD. 149: the encoder inserts nothing while its stream
            holds instructions QUIC has no credit for. 96: the 100 (Continue) a
            100-continue expectation asks for is sent; a caller's own 1xx, 14 (grease) and
            24 (abuse counting) are in the README's Not supported. Each covered row cites
            its `http3_streams_test` case; matrix rows 48 and 49.
      - [x] `rfc9114.md` 59, 72, 73, 76 and 32: TE's trailers is compared without case, in
            a head and in trailers; `:scheme` and `:authority` follow RFC 3986's syntax
            (`detail::scheme_syntax`, `detail::authority_syntax`), userinfo in an http or
            https `:authority` and a `:path` neither path-absolute nor "*" are malformed,
            and "*" is OPTIONS' alone (the matrix's new row 47); a CONNECT of `:method`
            and `:authority` alone reaches the handler, which answers it as any request
            (the matrix's row 15 now says so, and row 18's extended CONNECT says why it is
            refused); refused, ended and reset unidirectional streams give their credit
            back (the fix above). `http2` refuses "*" and userinfo but has neither the
            case-blind TE nor the scheme and authority syntax checks.
    - [x] Matrix rows the surveys contradicted: `rfc9114.md` (the matrix) row 10 now cites
          cases that send CR, NUL, a leading SP and a trailing HTAB, and SP and HTAB
          inside a value served; row 15, CONNECT (above).
    - [x] Closed without the change: `qpack_qifs_test` runs qifs's qpack-05 encodings
          (`netbsd.qif`, six encoders) and the error files, which are the corpus's whole
          RFC 9204 content; the qpack-02, -03 and -06 directories stay unrun (the lead,
          2026-12-25). A test decoder with the drafts' static tables would test a decoder
          the library does not ship, not RFC 9204; the alternative, that decoder in the
          test, buys no evidence about the wire.
      - [x] They cannot be run as qpack-05 is: qpack-06 is a symbolic link to qpack-05 in
            the corpus (revision da52cd93), and qpack-02 and -03 are encodings of earlier
            drafts whose static table differs from RFC 9204 Appendix A. Decoded as
            RFC 9204, all 122 qpack-02 files and 84 of 117 qpack-03 files fail, the first
            line wrong at a static index (read as `age: 0`, RFC 9204's index 2, where the
            QIF has `:method: GET`, HPACK's index 2; `content-length` where it has
            `:path`). Running them
            needs the drafts' static tables in the test, not the library (no deviation on
            the wire).
    - [x] Six `rfc9000.md` rows (5, 6, 101, 103, 153, 158), which cited `quic_h3spec`
          from h3spec's case list, each have a unit case of their own (reserved bits of
          each header form, empty Initial and Handshake packets, out-of-range parameters
          at their edges, server-only parameters from a client, the CONNECTION_CLOSE's
          frame type for unknown and forbidden frames).
  - [x] The QUIC interop runner, on a Docker image of a vtr endpoint, stays in M5 (decided
        by Claude under the owner's 2026-12-22 delegation, "make the best decisions for
        these three questions"; GAP-36 makes a protocol's known suites part of
        "implemented"). Each of its test cases is a ctest test under a minute, unchanged
        from the suite (a case over a minute is dropped by name and listed, not
        shrunk), in the last-line tier, the whole set within that tier's budget; each
        failure is a finding. Docker 29.1.3 runs it here, so the fallback (M5's QUIC
        declared partial for the runner, and the owner asked) is not needed.
    - [x] The runner at a pinned commit and its images by digest (decision 0221;
          `tools/interop/fetch-interop-runner.sh`), a server image of `quic_hq`
          (`tools/interop/qns/`, io_uring allowed for that service alone), and 40 ctests
          `quic_runner_<peer>_<case>`, 20 cases against quic-go and ngtcp2, labelled
          `interop-runner` for the last line's stage of that name: 571.9 s in all, each
          under a minute. Thirteen cases succeed against both peers. Fixed on the way:
          a nine-certificate chain, IPv6, `quic_hq`'s slots, and the server's early
          resend of its flight on a repeated client Initial (RFC 9002 6.2.3).
    - [x] Fixed: rebind-port and rebind-addr succeed against ngtcp2
          (`quic_runner_ngtcp2_rebind_port` 32.7 s, `quic_runner_ngtcp2_rebind_addr`
          33.9 s). The paths were validated all along (each PATH_CHALLENGE answered); the
          runner's tshark (4.2.2) could not read the client's capture: it skips a 1-RTT
          packet coalesced after Handshake packets, and ngtcp2's client sent its next
          1-RTT packets, after the server's ACK, with one-octet packet numbers, which
          tshark then reconstructs wrongly, so no client packet decrypted. Against
          ngtcp2's own server the client's first separate 1-RTT packet is a path MTU
          probe with a four-octet number, which sets tshark right; ngtcp2 probes only
          when the server's max_udp_payload_size is over 1200, and quic advertised its
          send size (1200). `config::max_udp_payload_size` now advertises what the
          receive buffers hold (RFC 9000 18.2), and `quic_hq` sets it to its buffers'
          2048 octets.
      - [x] Every server `quic::driver` runs advertises what it receives:
            `driver::serve` calls `endpoint::limit_receive` with its datagram pool's
            buffer size, which connections accepted after advertise as
            max_udp_payload_size (under a configured value, within `max_datagram_size`
            and 65527); hello-web's HTTP/3 host advertises 2048, where it advertised
            1200. `quic_endpoint_test` (each bound at its last value inside and first
            outside), `quic_adapter_test` (through the driver) and `hello_web_h3_twin`
            (the host's 2048) check it; 7 mutations killed (quic and hello-web specs).
            kvm-x86_64 `hello_web` +71 symbol bytes (`limit_receive` 39, the driver's
            `serve` +32), qemu-aarch64 +68; `hello_minimal` +0. A client sets its own
            (it advertises at `connect`, before a driver runs it). (From the batch's
            intent review and self-review, 2026-12-24.)
    - [x] Finding: rebind-port and rebind-addr against quic-go fail in the runner's
          tshark: quic-go's client uses zero-length connection IDs, so the server's first
          packet on the new path matches no connection by its addresses
          (`quic_runner_quic_go_rebind_port` 31.4 s, the finding kept). rebind-port fails
          the same way between quic-go's client and the quic-go and ngtcp2 servers
          (2026-12-23): a runner limitation, nothing quic can change. Closed without the
          change (the lead, 2026-12-24): quic-go's client fails the same way against
          quic-go's own server and ngtcp2's, so the runner's tshark is the cause; the
          finding stays recorded here. The alternative was matching packets on a new
          path by address alone, which RFC 9000 9 does not allow without a connection
          ID.
    - [x] Fixed: http3 succeeds against both peers (`quic_runner_quic_go_http3` 14.8 s,
          `quic_runner_ngtcp2_http3` 13.1 s). The image holds `hello_web_qns`
          (`examples/hello-web/qns/qns.cpp`) beside `quic_hq`, and `run_endpoint.sh` runs
          it for the case: hello-web's HTTP/3 path (web-host's `h3_service`, the server
          every web host's `web::h3` serves through, on an io_uring UDP socket, the
          credentials read by `linux_tls.hpp`) with the route in the program alone, a
          streaming handler of `/www`'s files (Content-Length before the first write,
          HEAD the head alone, 404 for what `www_name` refuses or is not a regular file;
          no new `web::` API, quic still depends on no http). The tests:
          `hello_web_qns_names` (5 cases), `hello_web_qns_files` (curl over HTTP/3: two
          files, HEAD, eight refusals); twelve mutations killed
          (`examples/hello-web/tests/mutations.json`). The http3 cases are registered by
          `examples/hello-web/CMakeLists.txt`, the others by quic's.
    - [x] Findings, unsupported against both peers (`run_endpoint.sh` refuses them), each
          a feature quic's README lists as not supported, not a defect: zerortt (0-RTT,
          RFC 9001 4.6), v2 (QUIC version 2, RFC 9369), connectionmigration (use of
          preferred_address, RFC 9000 9.6). Closed without the change (the lead,
          2026-12-24): boundaries listed in `libraries/net/quic/README.md`'s "Not
          supported" (lines 140 to 142); `tools/interop/qns/run_endpoint.sh` exits 127,
          the runner's "unsupported", for them. The alternative was the three features,
          none in M5.
- Under: Verification that single-protocol builds carry none of the other... (open)
  - [x] HTTP/1.1 and HTTP/2: `http2_only_footprint` (no HTTP/1.1 parser in `http2_hello`)
        and `http1_only_footprint` (no HTTP/2 or HPACK in `http_hello`); check-deps
        forbids `http` from depending on `http2`.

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
- From phase 12m, the http and http2 guides' defects (M5's path; the lead, 2026-12-25):
  - [x] A body that the client ends early (its side closed before a declared length, or
        before the last chunk) is never answered with a success (RFC 9112 section 8):
        `body_reader::fail` gives a streaming handler's response up at the failure, so
        nothing it writes, flushes or finishes after goes out, and the server answers 400
        ("request body incomplete", `bad_requests`) when none of the response went out,
        over a throw's 500 too, else closes with the response cut short (no last chunk);
        a reset gets nothing; a body that fails in the drain after the handler is
        answered the same; a buffered handler's cut body gets the 400 (it was closed
        without one). Nine cases of `http_cut_test`, one more of `http_pulled_test` (a
        pulling handler's throw after the cut), the old pulled case now expecting the
        400; `word_counter` lost its own 400 (`http_count_test.out`: `bad 4`); against
        `http_first`, 4 of 100 bytes and `SHUT_WR` get the 400. The README's hazard is
        removed. Ten mutations killed (`tests/mutations.json`).
    - [x] Closed without the change: the cost to images that read a body. The
          end-of-stream branch in `http::connection<>::read_body` (`.resume`) is
          hello_minimal kvm-x86_64 .text +48, .rodata +32, qemu-aarch64 .rodata +24, and
          web_app_uefi kvm-x86_64 .text +64, .rodata +16, qemu-aarch64 .rodata +24. It is
          RFC 9112 section 8's answer, which every body reader needs, not an unselected
          feature; the alternative, a cheaper encoding of the same branch, saves a few
          bytes at most (the lead, 2026-12-25).
  - [x] The defect behind it, `http2`'s own: a streaming handler's
        `response_stream::write` that finds no `resp_pool` buffer is answered at once and
        counted in `no_response_buffer`: 503 when the handler returns if the head has not
        gone out, else the stream reset (INTERNAL_ERROR) while the handler still runs. Two
        `http2_pool_test` cases (three rounds each, the next request served, the pool
        given back, `timeouts` 0); five mutations killed. hello_web kvm-x86_64 .text +144
        (`response_stream::write` +148); hello_minimal and web_app_uefi +0 on kvm-x86_64
        and qemu-aarch64.
