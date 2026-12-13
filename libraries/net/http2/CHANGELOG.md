# Changelog: http2

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Decision 0093 (arming a timer cannot fail): `server_stats::timer_failures` and
  `client_stats::timer_failures` are removed; the linger loop no longer checks the
  deadline's `active()`.

## 0.1.0

Experimental. Decision 0048.

- HPACK (RFC 7541): integers, Huffman both ways, the static table, a dynamic table in
  caller storage, a decoder that bounds its work and reports (without storing) lists over
  its limit, an encoder that lowercases names and announces table size changes.
- The HTTP/2 connection (RFC 9113) for either role, sans-I/O over caller storage: every
  frame type with its connection and stream errors, SETTINGS synchronization, flow
  control to 2^31-1, CONTINUATION, request and response validation, GOAWAY, and abuse
  limits (CONTINUATION floods, oversized blocks, rapid reset, PING, SETTINGS and control
  frame floods) ending the connection with ENHANCE_YOUR_CALM.
- Extensible priorities (RFC 9218): the Priority field and PRIORITY_UPDATE, a scheduler by
  urgency with incremental streams round robin; RFC 7540 priority signals ignored.
- Prepared HPACK header sets, at compile time or into caller storage.
- Server and client adapters over any byte stream and timer service, cleartext with prior
  knowledge; the server calls the buffered HTTP/1.1 handler type.
- Known hazards: whole bodies are buffered; no whole-request deadline.
