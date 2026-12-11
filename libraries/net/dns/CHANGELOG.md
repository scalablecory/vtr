# Changelog: dns

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-10, unreleased; phase 9)

- First version: the DNS message codec (`vtr/dns/message.hpp`, moved from `mdns`, with
  `reader::seek`) and its fuzz target `dns_message_fuzz` (now also over the response
  parser); a stub resolver with a cache (`vtr/dns/resolver.hpp`): A and AAAA, CNAME
  chains, negative caching (RFC 2308), RFC 5452's ID, port and question checks, server
  failover, doubling timeouts.
