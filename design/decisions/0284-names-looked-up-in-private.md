# 0284: Names looked up in private

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 11d
- Governs: `libraries/net/dns-over-tls/`, `libraries/net/dns/`,
  `libraries/net/net-config/`, `libraries/net/network/`

## Context

Phase 11d wants DNS over TLS (RFC 7858, RFC 8310) and EDNS (RFC 6891) for programs and,
after M6, for hello-web. Every finished call of vtr that takes a name asks the network for
it by itself: `web::client(net)`, `tls::connect(net, host, port)`, `ntp::ask(net, host)`.
The owner's direction for such layers: each has its own user, and finished ones are
composed over fine-grained protocols, DNS being the example (2026-12-26). What follows is
Claude's design, unless a line says otherwise.

## Decision

1. **A network, not a resolver.** `dns::over_tls net(plain, {server});` is a
   `net::network` over the one that the program has, and differs in whom it asks for
   names. With a resolver to pass along, whoever forgets it at one call sends that name in
   the clear, and nothing says so. It does not derive from `plain`: a derived one could be
   passed as the base, and would ask in the clear.
2. **Strict, and nothing else** (RFC 8310's Strict Privacy profile). A server is given by
   its address and by who it has to prove to be, a name or one exact certificate. Without
   a server that passes, a lookup fails. There is no option to fall back: a program that
   wants names at any price passes `plain`, chosen once, by a person or a setting.
   A server's address is never looked up, though RFC 8310 7.2 would allow it: that would
   be a question in the clear.
3. **The failure says why, in a domain of its own.** `dns::privacy_error` has one value
   for each reason, and `dns::no_private_names(e)` is true for all of them. The text is
   whole ("names could not be looked up in private: the name server's certificate has
   expired"), since `main` prints it behind whatever was being connected to. It is not a
   value of `net::connect_error`, because sixteen texts would then be linked into every
   program that connects, and because "why" is known to the network alone. A network may
   have a const member `raise_why_no_names()`; `net::connect` and `ntp::ask` call it where
   a lookup failed for lack of an answer, after the machine's own trouble (a cable, an
   address), and nowhere else.
   A program that switches over `net::connect_error` today sees no new value. Under
   `over_tls` it gets a `connection_failure` or `authentication_failure` whose domain is
   another one, so `e.is(net::connect_error::names_silent)` is false, and its last branch
   has to print `what()`. The one guide that has such a `catch` (`tls-connect`'s) does.
4. **One kept connection for each server**, which belongs to no lookup: it goes on when
   the lookup that began it gives up. Otherwise lookups with less patience than a
   handshake takes would never have an answer (0281's lesson). It is closed 10 s after its
   last answer. When a question is repeated, after 2 s, and its connection has said
   nothing since it left, the question goes out on a second connection too, since the
   first may be dead: a router that started anew says nothing. Never a third.
5. **A server that cannot be had is left alone for 1 s, doubling to 10 s.** RFC 7858 3.1
   suggests an hour (SHOULD), for a client that has another way to its names; a strict one
   has none, and the section lets a pinned client be "more aggressive". It was 30 s at
   first: a server that was well again was then missed for half a minute.
6. **`dns::question_stream` is the protocol alone** (RFC 7766's framing, IDs and matching,
   the padding of RFC 7830 and 8467), without I/O and memory, in `dns`: DNS over QUIC
   frames in the same way. The caller says with no default whether the stream is
   encrypted, which the class cannot see and on which padding depends.
   `dns::kept_connections` above it knows no TLS either. Whom to ask next, how long to
   wait and what to remember stay `dns::resolver`'s.
7. **EDNS over UDP in the finished resolvers**: 1,232 bytes, which every IPv6 link carries
   whole. RFC 6891 6.2.5 would begin with 4,096 (SHOULD); its 6.2.3 warns of fragments,
   and RFC 9715 recommends 1,400 at most and allows less. A server that drops such
   questions is asked without after 2 s, for each new name: which server it was is not
   remembered.
8. **The time comes first.** With a clock that was never set nothing is sent, and the
   lookup is not remembered as failed. `net::told_time` makes a clock of one answer of a
   time server, which is asked by its address.
9. **A machine's address is waited for before the servers are asked**
   (`net::machine::wait_for_way`). A `net::machine` waits up to 40 s for its address, and
   a lookup has 10 s: over a cable that loses 3 % of the frames 48 of 450 starts failed.

## Alternatives

- Deriving the client's profile from what the server offers (RFC 8310's Opportunistic
  profile): protects from nobody who can drop a packet, and is a second path through every
  lookup.
- `names_not_private` as a value of `net::connect_error` with the reason beside it: one
  text for sixteen reasons, or bytes in each `vtr::failure`.
- Kept connections over `tls-stream`, with less memory than `tls-connect`'s 64 KiB: some
  300 lines written a second time (buffers, wiping, reasons, the orderly end).
- Server names from DHCP or DDR (RFC 9462): whoever runs the network would choose who
  reads the names.

## Consequences

- A program that does not use it links none of `dns-over-tls`.
- What a person still sees on the way: the addresses that are connected to, and the name
  in most TLS connections' first message.
- A connection in steady use outlives its certificate's last day. Named in the README; no
  machinery for it.
- Not here: resuming a session (TFD-1) and raw public keys (TFD-2), both MUST of RFC 8310
  9 for its full TLS profile (`rfc7858.md` 19 and 28); DNSSEC and DANE.
- hello-web's hosts have no `net::network`. The kept connections take the place of their
  resolver's `Sockets`; 11d has the item.

## Evidence

- `dns_question_stream_test`, `dns_edns_test`, `dns_over_tls_connections_test` (with 300
  random evenings of two servers), `dns_over_tls_test`, `dns_over_tls_secure_test`,
  `dns_over_tls_memory_test`.
- The native stack: `dns_over_tls_office_test`. Of 1,000 seeds none failed in private;
  7 failed in the clear, where a question was lost three times.
- A real peer: `clinic_runs`, OpenSSL in front of dnsmasq.
- `rfc7858.md`, `rfc7766.md` and `rfc6891.md` in `research/protocols/compliance/`.
