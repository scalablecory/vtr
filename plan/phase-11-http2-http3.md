# Phase 11: HTTP/2, QUIC, HTTP/3

- [ ] HTTP/2 with HPACK, flow control, stream limits and prioritization.
- [ ] Prepared header sets for HTTP/2 and HTTP/3 (phase 7 concept): with the dynamic table
      off, headers are pre-encoded (static-table indices, literals, Huffman) at compile
      time into HPACK and QPACK field-section images, ready to frame.
- [ ] Write options on QUIC streams: `flush_and_shutdown_write` sets FIN on the last
      STREAM frame, and buffered stream data is coalesced into as few packets as fit.
- [ ] `quic`: transport, streams, recovery, congestion control, migration.
- [ ] HTTP/3 with QPACK.
- [ ] Protocol negotiation and pooled connections across versions, with per-core shards.
- [ ] BBR-family congestion control, WebSockets; WebTransport as standards mature.
- [ ] Verification that single-protocol builds carry none of the other protocols.
