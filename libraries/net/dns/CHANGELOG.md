# Changelog: dns

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-10, unreleased; phase 9)

- First version: the DNS message codec (`vtr/dns/message.hpp`, moved from `mdns`, with
  `reader::seek`) and its fuzz target `dns_message_fuzz` (now also over the response
  parser); a stub resolver with a cache (`vtr/dns/resolver.hpp`): A and AAAA, CNAME
  chains, negative caching (RFC 2308), RFC 5452's ID, port and question checks, server
  failover, doubling timeouts.
- Review P9A (2026-12-11): a query's receive deadline that cannot be armed fails the
  attempt (`no_resources`) instead of waiting with no bound; an empty NOERROR without an
  SOA from a server that does not recurse, or with NS records (a referral), moves to the
  next server (`resolver_stats::referrals`; `response::referral`,
  `response::recursion_available`); a canceled lookup ends with `status::canceled`, and its
  send takes the token; `named_endpoint` over IPv6 falls back to the A record, mapped, when
  the name has no AAAA. Query ports are random per query on the native stack (netstack
  draws a peerless port with RFC 6056 algorithm 1), and `uring::udp_socket_source` gives
  kernel sockets; both pass the socket source contract
  (`vtr/io/testing/socket_source_contract.hpp`).
