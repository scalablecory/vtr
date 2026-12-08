# Phase 10: Crypto, X.509, TLS (M4)

Libraries: `crypto`, `x509`, `tls`.

- [ ] Established primitives only, constant-time, with CPU acceleration selected at
      initialization. Validation against published test vectors.
- [ ] An entropy source on each native target.
- [ ] X.509 parsing and path validation.
- [ ] TLS 1.3 state machines, record layer, ALPN and resumption behind a crypto-provider
      interface.
- [ ] Interoperability testing, fuzzing and an independent security review before any
      production claim.
- [ ] Write options through TLS (phase 7 contract): `flush` seals buffered plaintext
      into records and flushes the transport; `flush_and_shutdown_write` also sends
      close_notify (TLS 1.3 half-close, RFC 8446 6.1), coalesced with the last record
      and the TCP FIN where possible.
- [ ] HTTPS integration; verification that a plaintext-only build contains no TLS code or
      per-connection state.

Decision to close: crypto provider contracts.

Exit criteria: M4 reached.
