# Phase 11e: Pooled connections, WebSockets and the rest of HTTP (M18)

Split from phase 11 on 2026-12-17, when the phases were aligned with the milestones:
the HTTP and QUIC work hello-web (M5) does not need. It is part of M18, the rest of the
libraries (`plan/milestones.md`, "The milestones after M4"). The items moved here word
for word.

Order: the pool is written on phase 12f's connection-factory concept, so 12f comes
first (`PLAN.md`, "Ordering"). Phase 11's HTTP/3 and phase 11b's verdict are M5's, so
the pool is written once, on the stream contract that stands. WebSockets'
permessage-deflate follows 12d's `compress`.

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
