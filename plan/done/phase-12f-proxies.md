# Phase 12f: proxies and connection factories: ticked items

The ticked items of [phase 12f](../phase-12f-proxies.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

## Items

- [x] The decision record, for the owner: the connection factory concept. Drafted:
  decision 0106 (the concept proved by a probe on g++-14 and clang++-20). Settles:
  - what a factory is given: a destination (an address and port, or a host name and
    port: a SOCKS5 or CONNECT proxy is handed names it resolves itself, so the
    destination type carries a name without resolving it here), a cancel token and an
    attempt deadline; what it yields: an `io::byte_stream` it owns the lifetime of, and
    the peer it reached;
  - one concept with an associated `stream_type`, so a proxy factory is a template over
    its inner factory (`socks5_connector<Inner>`) and composes by nesting: SOCKS over
    TCP, CONNECT over TLS over TCP (an HTTPS proxy), SOCKS over CONNECT, with no virtual
    calls and no type erasure unless asked for (a type-erased factory is a separate,
    opt-in adapter for code that picks the proxy at run time);
  - errors under decision 0096: which ends are values (the name does not exist, refused,
    unreachable, the proxy refused the destination, canceled) and which throw; one
    status vocabulary shared by every factory, mapping SOCKS5 reply codes (RFC 1928 6)
    and CONNECT status codes onto it without losing the proxy's own code;
  - how `dns::stream_source` and `dns::connector` relate to it (the TCP source becomes
    the address factory; the connector becomes the by-name factory over it), and where
    the concept lives (`async-io`, beside `byte_stream`, so `http` does not depend on
    `dns`; the dependency lists in `tools/check-deps/` updated);
  - pay-for-use: a composition with no proxy carries none of the proxy code, fields or
    configuration (a footprint gate).
  - [x] The owner's answers (2026-12-14): SOCKS4 and SOCKS4a are supported (item 12);
    the rest decided by Claude under the owner's delegation as the record wrote it:
    refused, unreachable and a SYN timeout of an active open are values (item 5; the
    stacks' connect functions change in the next item), a proxy's own timeout reports
    `unreachable` with its code, and a run-time proxy choice uses `any_connector`.
