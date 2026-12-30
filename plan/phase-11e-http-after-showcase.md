# Phase 11e: Pooled connections, WebSockets and the rest of HTTP

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

The HTTP and QUIC work that hello-web does not need.

**Reached when** every item below is done, or closed by the lead with its reason.

Order: the pool is written on phase 12f's connection-factory concept, so 12f comes first.
WebSockets' permessage-deflate follows 12d's `compress`.

## Items

- From phase 11 (2026-12-17):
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
  - [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), each landing with
        its library (split on 2026-12-17 from phase 11's item of the same first line,
        whose other lines are M5's):
    - the Autobahn suite for WebSockets in both roles.
- From phase 11, The QUIC interop runner (decision 0221):
  - [ ] Finding: ecn (quic-go unsupported, ngtcp2 failed): quic sends no ECN
        codepoints and validates none (RFC 9000 13.4).
    - [ ] Not started (2026-12-23): no I/O layer carries a codepoint. The work is an
          interface change first: `io::datagram_socket`'s send and receive take and give
          the IP ECN field (uring through IP_TOS / IPV6_TCLASS and the IP_RECVTOS /
          IPV6_RECVTCLASS control messages, the native stack's IPv4 and IPv6 headers,
          the simulator), every implementation and caller converted together, with one
          contract case for the three; then quic's side (ECT(0) on sends, the counts in
          ACK_ECN, validation and its fallback, RFC 9000 13.4.2; CE as a congestion
          event, RFC 9002 7.1), chosen at compile time so a program without it pays
          nothing. quic's frame codec already reads ACK_ECN's counts.
- From phase 11, A bound on a connection no request uses, and what QUIC's own stream buffer holds of a response timed:
  - [ ] Many addresses that each take a little before every stall deadline still
        hold every slot (no minimum rate; a bound between writes, as nginx's).
- From phase 12g, what a live operation waits on:
  - [x] `web::h3` in the images of `platforms/web-host` (`uefi` and `sim`) has room for
        4 MiB of datagrams, not for eight: `bind_native_h3` asks the socket for it. On the
        shop's image, of 128 connections a second, 1 to 54 had no answer in 5 s in 28 of
        30 seconds with eight, and none with the longer queue (KVM, 2026-12-29). For the
        images of `web-host` a twin sends 100 datagrams while nobody reads.
  - [ ] The same shown on an image of `platforms/web-host` under KVM: many new
        connections a second over HTTP/3, each with its answer.
  - [x] `web::serve` with `web::h3` over a network without `hold_datagrams` does not
        compile, and says that a class around a network passes the call on
        (`web_server_refused_27`).
  - [ ] HTTP/3 flow-control credit: partial, not built. The route, agreed with
        the lead:
        - a quic accessor for a stream's send credit, stream versus connection
          (quic tells only `unacknowledged(id)`);
        - a "no progress across a sweep" rule, so that there is one record per
          wait (`expire_stalled` restarts its deadline at every octet taken);
        - the server comparing before and after per stream, so that no field is
          added to `stall_sweep` for HTTP/3 users who do not want it.
