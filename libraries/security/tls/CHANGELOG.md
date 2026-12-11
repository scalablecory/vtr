# Changelog: tls

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decisions 0045, 0047). The first slice
  of TLS 1.3 (RFC 8446), without the handshake state machines: the key schedule (7.1 to
  7.3, 4.6.1) over any `crypto::hash`; the record layer (5) over the three suites as
  types and a static `suite_list`; the handshake message codec (4) with the extensions in
  scope, and handshake reassembly.
