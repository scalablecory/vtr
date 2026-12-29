# Changelog: dns-over-tls

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `kept_connections`, connections to name servers that many lookups of a
  `dns::resolver` share (RFC 7766, RFC 7858).
- Known hazards (README): The opener decides what is secret. A certificate is checked when
  the connection is opened.
