# dns-over-tls

Status: experimental (0.1.0). Decision 0284.

Names: target `vtr::dns-over-tls`, include `<vtr/dns/...>`, namespace `vtr::dns`.

Name servers asked over connections that nobody on the way can read, for a
`dns::resolver`. A connection to each server is kept, and many lookups ask over it at
once. How a connection is opened and secured is given by the caller.

- One connection to a server for all lookups, begun by the first and closed after 10 s
  without an answer.
- Questions that are open when a server hangs up are asked again on a new connection.
- A dead connection costs one wait of 2 s: the question is then asked on a second one too.
- A server that cannot be had is left alone for 1 s, doubling to 30 s, and why is told.

API: `vtr/dns/kept_connections.hpp` (`kept_connections`, `stream_opener`, `unreachable`).

Untrusted input: what a server puts on the stream, read by `dns`'s `question_stream`; fuzzed by `dns_question_stream_fuzz`.

## Files
- `include/vtr/dns/kept_connections.hpp`: the connections and their questions, with the
  table of what ends one.
- `tests/name_servers.hpp`: name servers that a test tells how to behave.

## Ownership, cancellation, allocation
`kept_connections` owns its connections, and each is a detached coroutine that it may
destroy whenever that waits. So the opener's stream must not touch a buffer once the read
or write that had it was destroyed: `tls::secure_stream` does not. A lookup owns its
question alone. One that is stopped gives the question up, and the connection goes on. No
lookup may be under way when the object goes.

A connection and the frames of its coroutine come from `alloc::default_pool`.

### Errors
Nothing is thrown at a lookup: it ends with a `dns::status`. A question fails at once
(`server_failure`) when its server cannot be had, and `trouble()` then has the code and
domain of what the opener threw. Without memory for a connection it is `no_resources`;
when the memory runs out later, while the connection is opened, the server counts as one
that cannot be had, for `no_space`.

## Limits and frames
- 3 servers, 2 connections to each, answers of 2,048 bytes with their length; a longer one
  fails its question, and the connection goes on.
- 10 s to open a connection, and 10 s without an answer before it is closed.

## Known hazards
- **The opener decides what is secret.** Questions are padded, which RFC 7830 6 allows on
  an encrypted connection alone, and nothing here can see whether it is one.
- **A certificate is checked when the connection is opened.** One that is used without a
  pause stays open past the certificate's last day.

## Not supported
Session resumption, raw public keys as RFC 7858 4.2 pins them, and falling back to a
server in the clear: a lookup fails instead.

## Verification
`dns_over_tls_connections_test` (20 cases) has servers that answer late, in another order,
in pieces, too long, not at all or to what nobody asked, that hang up, read nothing or are
not there, and 300 random evenings with two of them, after each of which all is well
again. `dns_over_tls_memory_test` (1 case) refuses the memory for each part of a
connection. `dns_over_tls_secure_test` (3 cases) runs over TLS: one connection for several
questions, a goodbye whichever way it ends, a certificate for another name, and an owner
that goes at any moment.
