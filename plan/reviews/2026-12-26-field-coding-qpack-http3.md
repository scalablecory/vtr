# `field-coding`, `qpack` and `http3`: adversarial review

Index: ids `FQ3-`. Subject: `libraries/net/field-coding`, `libraries/net/qpack` and `libraries/net/http3`: prefix integers and Huffman, QPACK's table, encoder and decoder, the HTTP/3 server connection and server.

Reviewed at 2a18834fc by a session that wrote none of it (phase 11's "Adversarial review
(fresh session) of field-coding, qpack and http3"). Nothing was fixed. "Confirmed" means a
test case in [`2026-12-26-field-coding-qpack-http3.patch`](2026-12-26-field-coding-qpack-http3.patch)
fails at this commit on linux-gcc (`tools/check.py test TARGET "CASE" -p linux-gcc`); each
is written to pass once fixed. "Plausible" means found by reading, with the path through
the code given, and no repro.

The machine was shared with a build-heavy worker, so the review built only the four test
targets the repros live in (`qpack_test`, `http3_server_test`, `http3_streams_test`,
`http3_pulled_test`), one at a time, and ran no mutation spec (see "Tests that pass
anyway").

## What was read

In full: field-coding's `integer.hpp`, `huffman.hpp`, `src/huffman.cpp`, `writer.hpp`;
qpack's `error.hpp`, `table.hpp`, `src/table.cpp`, `static_table.hpp` (the lookup; the
table's rows not checked against the RFC), `decoder.hpp`, `src/decoder.cpp`,
`encoder.hpp`, `src/encoder.cpp`; http3's `frame.hpp`, `src/frame.cpp`, `connection.hpp`,
`detail/bytes.hpp`, `detail/stream_record.hpp`, `detail/fields.hpp`, `src/connection.cpp`,
`src/request.cpp`, `src/response.cpp`, `server.hpp`, `detail/server_impl.hpp`,
`detail/server_stream.hpp`. Sampled: `testing/client.hpp` (the exchange record and its
reset handling), the test fixtures (`http3_fixture.hpp`, `http3_server_scenario.hpp`,
`qpack_fixture.hpp`) and the tests nearest each finding; the RFC 9204 rows for 2.1.1 and
2.2.2.2 and the RFC 9114 rows for 4.1 to 4.3. Not read: the fuzz targets, benchmarks,
examples, READMEs past what the close-out cites, `USAGE.md`, the QIFS harness.

Field-coding was read against RFC 7541 5.1, 5.2 and Appendix B (the canonical-code
decoder's long path, its padding rules, the integer limits of both widths, the writer's
all-or-nothing rule, `read_text`'s cursor): no finding.

## Confirmed bugs

### FQ3-1 — confirmed: a buffered or awaited handler's response without content (a HEAD's, a 204 or 304) with a body written is reset with H3_INTERNAL_ERROR

`include/vtr/http3/detail/server_impl.hpp:692-720` (`server::answer`) against
`src/response.cpp:257-303` (`respond_head`, `respond_data`). High.

- `answer` sends the head with `end = length == 0`, then the body through `respond_data`.
  For a HEAD request, or a status of 1xx, 204 or 304, `respond_head` sets `no_content`,
  `out_fin` and `at = answered` (the head ends the stream). `respond_data` then refuses
  the stream (`at != responding`), so `answer` calls `reset(id, internal_error)`: the
  stream is reset after its head and FIN were handed to QUIC.
- Repro: `http3_server_test` "http3 server: a HEAD answered by a handler that writes a
  body, and a 304 with one, are their heads alone, never a reset": the scenario's
  ordinary handler shape (write the body, the same code for GET and HEAD) gets
  `reset_code` 0x102 and no status for both requests. Every `HEAD` to an http3 server
  whose handler writes its body (the M1 web app's pages, hello-web's) fails this way.
- http2's `answer` ends at the head for `no_content || length == 0 || head_request`
  (`libraries/net/http2/include/vtr/http2/detail/server_answer.hpp`); http3's lacks the
  last two. The streaming kind is not affected: `response_stream::write` and `end` check
  `response_ended` first.
- **A fix must hold:** `answer` ends at the head when the head ended the stream
  (`response_ended`, or the same three conditions), and `respond_data`'s comment ("a
  response without content drops the bytes") becomes true or is corrected (see the
  documentation table).

### FQ3-2 — confirmed: a request retired with a field section unread sends no Stream Cancellation, so the peer's encoder keeps that section's entries pinned for the connection's life

`src/response.cpp:61-70` (`maybe_retire`), `:364-379` (`release`), `:325-357`
(`expire_stalled`), `:392-406` (`reset`), against the three places that do write one
(`on_peer_reset`, `stream_error`, `answer_here`, each only `if (s.section_unread)`).
Medium.

- RFC 9204 2.2.2.2: "When an endpoint receives a stream reset before the end of a stream
  or before all encoded field sections are processed on that stream, or when it abandons
  reading of a stream, it generates a Stream Cancellation instruction". The server
  abandons reading (STOP_SENDING H3_NO_ERROR, then the record removed) in
  `maybe_retire`, and drops records in `release` (gone), `expire_stalled` (unclaimed) and
  after `reset`, none of which write one.
- Repro: `http3_pulled_test` "http3 pulled: a request answered while its trailers wait on
  QPACK cancels their section": a pulled request's trailers reference an entry the
  encoder stream has not delivered; the handler reads the body, the trailers block, and
  it responds. The record is retired without a cancellation; once the inserts arrive the
  server sends only an Insert Count Increment, and the client's encoder still holds the
  section (`unacknowledged()` 1, expected 0). The pinned entries can never be evicted, and
  each such stream takes one of the encoder's section records (`encoder_sections`, 32 in
  ours) until the encoder falls back to static references.
- The broader case has no repro: a request answered before its trailers are read at all
  (413 on a gathered body, an early answer to a pulled one) abandons reading with no
  section seen, so `section_unread` is false and no cancellation goes either, though the
  peer's trailers may reference the table. The rule's "abandons reading of a stream" is
  not conditioned on a section having been seen.
- **A fix must hold:** every path that stops reading a request stream or drops its record
  before its end was read writes a Stream Cancellation when our table capacity is not 0
  (the RFC lets a decoder with capacity 0 omit it), once per stream; the qpack header's
  "with a section unread" wording and the RFC 9204 row #9 change with it.

### FQ3-3 — confirmed: the peer's STOP_SENDING while a request's field section waits on QPACK is undone by the section's decoding: the request is offered after its response was stopped

`src/connection.cpp:210-225` (the `stop_sending` event: an unclaimed request in phase
`headers` or `body` gets `at = answered`, its record kept) against `src/request.cpp:222-226`
(`decode_section`: `trailers = s.pulled || s.at != phase::headers`, then `at =
trailers_done`). Low to medium.

- A record set to `answered` keeps `blocked`. When the encoder stream catches up,
  `retry_blocked` decodes it: `at` is not `headers`, so the section counts as trailers and
  `at` becomes `trailers_done`, which `read_request` then reads to the end and `offer`s.
- Repro: `http3_streams_test` "http3 server: a request the peer stopped while its trailers
  waited on QPACK is never offered": head, DATA and blocked trailers, then the client's
  STOP_SENDING, then the inserts and FIN; the request is offered (1, expected 0). The twin
  without the STOP_SENDING is offered, as it should be. The handler then answers a stream
  QUIC has reset; the queued response never drains, and the record lives until a stall
  sweep (none without `stall_timeout`).
- The same path with the head blocked (phase `headers`): the head's lines are taken for
  trailers, `keep_trailers` refuses their pseudo-header names and the stream takes a
  stream error (H3_MESSAGE_ERROR, counted in `stream_errors` and `protocol_answers`) after
  a Section Acknowledgment; harmless on the wire but miscounted.
- **A fix must hold:** a stopped record's phase is not overwritten by a later decode (or
  the stop clears `blocked` and cancels the section, FQ3-2), and the record goes once its
  input is read.

### FQ3-4 — confirmed: the QPACK encoder evicts entries whose insertion the decoder has not acknowledged

`src/encoder.cpp:250-253` (`encode`'s insertion test: `evicts_to <= pinned()`, never
`evicts_to <= known_`). Low (a MUST of RFC 9204 2.1.1; no decoder can detect it).

- RFC 9204 2.1.1: "A dynamic table entry cannot be evicted immediately after insertion,
  even if it has never been referenced. Once the insertion of a dynamic table entry has
  been acknowledged and there are no outstanding references to the entry in
  unacknowledged representations, the entry becomes evictable." and "the encoder MUST NOT
  insert that entry". `pinned()` covers the second condition only.
- Repro: `qpack_test` "qpack encoder: an entry whose insertion is not acknowledged is
  never evicted": with no blocked streams allowed (inserts are made for later sections,
  never referenced at once), a second insert evicts the first before any Insert Count
  Increment: `first()` 1, Known Received Count 0. With SETTINGS_QPACK_BLOCKED_STREAMS 0
  from the peer, every insert past the capacity does this.
- RFC 9204 row #1 ("does not evict an entry an unacknowledged section references", met)
  states only half the rule.

## Plausible bugs

### FQ3-5 — plausible: a blocked section whose retry is refused its scratch keeps `blocked`, and the next retry decodes an empty section and closes the connection

`src/request.cpp:184-190` (`decode_section`'s scratch refusal: `section.release()`,
`answer_here(503)`, `blocked` left true), `:257-269` (`retry_blocked`), `src/decoder.cpp:172-174`.

- On a retry (`s.blocked`), a refused `decode_scratch` answers 503 but leaves `blocked`
  and `blocked_` as they were. `answer_here`'s `maybe_retire` removes the record only when
  its 503 went whole into QUIC; if the stream's credit is short, the record stays. The
  next encoder-stream read retries it: the section is empty, `read_prefix` fails, and the
  whole connection closes with QPACK_DECOMPRESSION_FAILED. Meanwhile it counts against
  SETTINGS_QPACK_BLOCKED_STREAMS.
- Not reproduced: it needs the budget heap to refuse the retry's take and the 503 to find
  the stream's send window full at once. **A fix must hold:** every exit from a blocked
  record clears `blocked` and `blocked_` (one helper), and a retry skips a record whose
  section was dropped.

## Incomplete mechanisms and hazards

### FQ3-6 — hazard: `respond` and `respond_head` take a 1xx as the whole response and end the stream; `respond` takes any status

`src/response.cpp:131-136`, `:241-275`. `respond_head`'s comment says a 1xx ends the stream,
as it does: a client gets an interim head and FIN, an incomplete response (RFC 9114 4.1:
one final response follows any interim ones). There is no way to send 103 (Early Hints)
except the built-in 100-continue. `respond` and `respond_head` also accept a status past
999 (`1200` is written `200`). `server` guards both with `valid_status`; a
`server_connection` caller has no guard. A 1xx should be interim (the stream left open,
the phase unchanged) or refused, and a status outside 100 to 599 refused.

### FQ3-7 — hazard: the decoder drops the N (never-indexed) bit

`src/decoder.cpp:329-351`: 4.5.4 and 4.5.6's N bit is read nowhere, and `field_line` has
no place for it. RFC 9204 4.5.4: an intermediary "MUST use a literal representation to
forward this field line". The server terminates requests, so nothing in the tree forwards
one today; a proxy built on `qpack::decoder` (or a gateway to HTTP/2) cannot honour it.
The README should say so until `decoded` carries the bit.

## Performance

### FQ3-8 — every encoder-stream read retries every blocked stream with a fresh heap block

`src/connection.cpp:499` calls `retry_blocked` after each encoder-stream read, and
`decode_section` (`src/request.cpp:182-184`) takes a `decode_scratch` of twice the
section plus 48 octets a line before `decode` can say it is still blocked. A peer that
sends its encoder stream an octet per STREAM frame, with SETTINGS_QPACK_BLOCKED_STREAMS
(16) streams blocked on sections near four times max_field_section_size, makes the server
take and give 16 blocks of about 150 KB per octet, with no inserts at all. Retry only when
`insert_count()` reached a record's Required Insert Count (keep it in the record), and
take the scratch after the prefix is read.

## Tests that pass anyway (mutations)

Not run: the machine was shared with a build-heavy worker, and each spec builds a mutant
per entry. qpack's `tests/mutations.json` (225 lines) and http3's (792 lines) should be
rerun with `--since main` once the fixes land. Mutants the patch's cases kill, to be
added with the fixes: FQ3-1's `length == 0` in `answer` (to `length == 0 ||
s.h3.response_ended(id)` and back), FQ3-4's `evicts_to <= pinned()` (with the
acknowledgment bound added, its removal).

## Documentation that disagrees with the code

| path:line | says | code does |
|---|---|---|
| `libraries/net/http3/include/vtr/http3/connection.hpp:245-248` | `respond_data`: "A response without content drops the bytes" | a no-content head sets `at = answered`, so `respond_data` returns false before the drop (FQ3-1) |
| `libraries/net/qpack/include/vtr/qpack/decoder.hpp:243-244` | the caller writes a Stream Cancellation "for a stream it reset or stopped reading with a section unread" | RFC 9204 2.2.2.2 asks for one on abandoning a stream whether a section was seen or not (FQ3-2) |
| `research/protocols/compliance/rfc9204.md` row #1 (2.1.1) | the encoder does not evict an entry an unacknowledged section references: met | the rule also requires the insertion acknowledged (FQ3-4) |
| `research/protocols/compliance/rfc9204.md` row #9 (2.2.2.2) | met, `http3` makes it, cited test "qpack RFC 9204 B.1 to B.5" | that test writes no cancellation; http3 writes one on three of its paths (FQ3-2) |
| `libraries/net/http3/include/vtr/http3/connection.hpp:236-237` | a response without content "(HEAD, 1xx, 204, 304)" ends the stream after its head | true, but for 1xx that is an incomplete response (FQ3-6) |

Checked and found correct: field-coding's header comments on integer limits, padding and
`read_text`'s cursor; `table.hpp`'s storage and compaction claims; `decoder.hpp`'s bounded
partial instruction (`max_partial`); `connection.hpp`'s frame rules (control stream,
request stream order, reserved types, one-integer payloads), its 431/413/503 paths and
the 4.2/4.3.1 checks in `build_head`; `server.hpp`'s handler-kind and HEAD-for-streaming
statements.

## Close-out answers

1. **Unwritten contracts.** `decode()`'s dynamic-table views are valid "until the next
   on_encoder_stream", and http3 relies on copying them before it reads the encoder
   stream again (it does, in `build_head` and `keep_trailers`). `stream_record::blocked`
   must be cleared on every exit, or `retry_blocked` decodes a dropped section (FQ3-5):
   no comment says the record's phase and `blocked` must change together. `answer_here`
   must be followed by `find(id)` because it may remove the record (it says so in its
   return value, not in a comment on its callers).
2. **Contracts without cases.** qpack `encoder.hpp`'s "the eviction it needs touches no
   entry an unacknowledged section references" has a case; the RFC's other half (an
   unacknowledged insertion) had none (FQ3-4). `connection.hpp`'s "Requests": "the
   stream's remaining input then refused with STOP_SENDING" has no case where a section
   referencing the table follows (FQ3-2). `respond_data`'s "A response without content
   drops the bytes" has no case (FQ3-1).
3. **Callers that repeat an old belief.** FQ3-1: `server_impl.hpp`'s `answer` comment
   ("its head, then its body ... a DATA frame each") and `server.hpp`'s "A buffered or
   awaited response is sent when its handler ends: its head, then its body". FQ3-2: the
   qpack header and RFC 9204 row #9.
4. **Rows that cite a dispatcher.** RFC 9204 row #9 cites a qpack test for a rule only
   http3 enforces; it should cite `stream_error`/`on_peer_reset`/`answer_here` and an
   http3 case ("a client reset of a blocked request cancels its section").
5. **Comments checked and found wrong.** The table above.

## Status changes for the owner

- RFC 9204 row #1 (2.1.1): `partial: an unacknowledged insertion is evicted` (FQ3-4).
- RFC 9204 row #9 (2.2.2.2): `partial: no cancellation when a request is retired, released
  or stalled with a section unread, nor when reading is abandoned before a section`
  (FQ3-2).
- http3's buffered and awaited kinds: `partial: HEAD, 204 and 304 with a written body are
  reset` (FQ3-1), until fixed; it is user-visible on every HTTP/3 composition.
- Each finding goes into phase 11's carried items with this report's path and id; changing
  the phase's status is the owner's decision.
