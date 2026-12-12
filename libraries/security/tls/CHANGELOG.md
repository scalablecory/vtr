# Changelog: tls

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decisions 0045, 0047). The first slice
  of TLS 1.3 (RFC 8446), without the handshake state machines: the key schedule (7.1 to
  7.3, 4.6.1) over any `crypto::hash`; the record layer (5) over the three suites as
  types and a static `suite_list`; the handshake message codec (4) with the extensions in
  scope, and handshake reassembly.
- The client and server state machines (decision 0047 amendment 1), sans-I/O over a
  static provider: negotiation with HelloRetryRequest and the cookie, middlebox
  compatibility, X25519/P-256/P-384, ECDSA and Ed25519 signing, certificate
  verification through x509 (RSA only when the provider names it), SNI, ALPN,
  resumption with sealed, rotated tickets (`ticket_keys`), KeyUpdate (sent when a key is
  due, answered when requested), close_notify and alerts. 0-RTT is rejected and client
  certificates are answered with an empty Certificate. Tested against the RFC 8448
  traces byte for byte, client against server in memory, a hand-played misbehaving peer,
  a fuzz target over whole conversations and OpenSSL 3; footprint gates for no-RSA,
  server-only and client-only builds.
- `crypto` key types without a `generate` for the provider's generator get their
  private key from its bytes (`group::generate`).
