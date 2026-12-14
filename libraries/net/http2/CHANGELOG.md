# Changelog: http2

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The adapter follows http's field entries (no `max_fields`): a request without a body
  points its head at the decoded field list; one with a body rebuilds its fields in the
  request buffer's spare room when it completes (431 when they do not fit), its field
  count stored in 16 bits. `server_config::valid` no longer checks a field limit.
- A `valid()` on `config`, `server_config` and `client_config`, refused where it is
  used: a `connection` with an invalid config starts failed and writes nothing (not even
  SETTINGS outside RFC 9113 6.5.2's ranges), `serve()` returns at once, a server
  connection closes its stream at once (the new `server_stats::invalid_config`), and
  `client::exchange` sends nothing and fails every response.
- Tests renamed `tests/http2_*.cpp` (the ctest names are unchanged); README to the
  `Names:` line and the fixed headings.
- `tests/mutations.json`: fourteen entries named `src/connection.cpp` after its split
  into `connection_*.cpp` and no longer applied; each names its file again.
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
