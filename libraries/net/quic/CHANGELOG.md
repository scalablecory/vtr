# Changelog: quic

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

Experimental. Decision 0059.

- QUIC version 1 (RFC 9000) for either role, sans-I/O over caller storage: long and short
  headers, coalesced packets, every frame type with its errors, connection IDs (issue,
  retire, the active limit, an issue budget), streams with flow control and the stream
  state machines, stream limits, idle timeout, closing and draining, stateless reset,
  Version Negotiation, Retry, path validation, client migration and the server following
  it, anti-amplification.
- Packet protection (RFC 9001): Initial secrets, AES-128-GCM, AES-256-GCM and
  ChaCha20-Poly1305 with header protection, Retry integrity, key update in both
  directions, the AEAD limits. The TLS handshake plugs in through a narrow interface
  (`vtr/quic/tls.hpp`): CRYPTO bytes per level in, handshake bytes and secrets per level
  out, transport parameters as an extension.
- Loss detection and congestion control (RFC 9002): RTT estimation, packet and time
  thresholds, the probe timeout with the anti-deadlock probe, NewReno, persistent
  congestion.
- Write options on streams: `flush_and_shutdown_write` puts FIN on the last STREAM frame;
  buffered data leaves in as few packets as fit.
- A server endpoint (routing by connection ID, Version Negotiation, Retry tokens, rate
  limited stateless resets) and a driver over any `io::datagram_socket` and
  `io::timer_service`.
