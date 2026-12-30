# Changelog: dns-over-tls

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: `kept_connections`, connections to name servers that many lookups of a
  `dns::resolver` share (RFC 7766, RFC 7858).
- `over_tls`: a network on which `web::client`, `tls::connect`, `ntp::ask` and
  `net::connect` look names up over DNS over TLS, and `privacy_error`, which says why no
  name server could be asked. On a `net::machine` the first lookup waits for the machine's
  address (decision 0284).
- `over_tls` says what the processor has for AES when the network below does, and its own
  connections use it.
  Usage guide unchanged: no program has to do anything for it.
- `over_tls::hold_datagrams`, when the network below has it: an HTTP/3 server on it held
  eight datagrams of a burst.
  Usage guide unchanged: a server's library asks, and a program does not.
- Usage guide, with programs that run against a real name server (OpenSSL and dnsmasq).
- Known hazards (README): The addresses are not hidden. A certificate is checked when the
  connection is opened. NTP is not authenticated. Out of memory while a connection is
  closed ends the program (TSM-1). `kept_connections`: the opener decides what is secret.
  A name at whose question the server always hangs up.
