# qpack

Status: experimental (0.1.0). Decision 0125.

Names: target `vtr::qpack`, include `<vtr/qpack/...>`, namespace `vtr::qpack`.

QPACK (RFC 9204), HTTP/3's field compression: the static and dynamic tables, a decoder
and an encoder, as sans-I/O state over caller storage. It knows no streams, frames or
QUIC: its caller (`http3`) carries the encoder and decoder streams and the field
sections, and closes the connection with the error codes it returns. It depends only on
`core` and `field-coding` (the integers, literals and Huffman code it shares with HPACK).
[USAGE.md](USAGE.md) shows it in use.

- The static table (generated from RFC 9204's source), and a dynamic table addressed by
  absolute index in a byte ring and a slot ring the caller gives.
- A decoder: encoder instructions applied whole, a partial one left for the caller and
  one that cannot fit refused as soon as its length is read; field sections decoded
  into caller spans, a section ahead of the table reported `blocked` without consuming
  it, each literal's never-indexed bit reported where the caller asks
  (`decode_output::never_indexed`, for an intermediary to forward it); Section
  Acknowledgment, Stream Cancellation and Insert Count Increment written on request.
- An encoder: inserts within a share of the capacity, never evicting an entry whose
  insertion is unacknowledged or that an unacknowledged section references, references
  unacknowledged entries only while the stream may block, and writes static references and
  literals when its section records are full; decoder instructions applied.
- Every error RFC 9204 6 names, as a value with its HTTP/3 code.

API: `vtr/qpack/decoder.hpp` (`decoder`, `decode_output`, `decoded`),
`vtr/qpack/encoder.hpp` (`encoder`, `indexing`, `section_record`, `written`),
`vtr/qpack/table.hpp` (`dynamic_table`), `vtr/qpack/static_table.hpp`,
`vtr/qpack/error.hpp`.

```cpp
qpack::dynamic_table table(bytes, slots); // bytes: the advertised maximum capacity
qpack::decoder dec(table, scratch);       // scratch: as many octets again
const auto used = dec.on_encoder_stream(encoder_stream_bytes); // error: encoder_stream_error
const auto section = dec.decode(field_section, {out_bytes, fields, max_list_size});
if (section && section->blocked) { /* hold it; decode again after more instructions */ }
```

Examples, the guide's: `examples/qpack_first.cpp` (three responses encoded, decoded and
acknowledged), `qpack_blocked.cpp` (a section ahead of its entries, and an encoder stream
cut inside an instruction), `qpack_refused.cpp` (each error, and a section past the
output).

Standards: RFC 9204 (June 2022).

Untrusted input: field sections and encoder-stream instructions from a peer's encoder,
and decoder-stream instructions from a peer's decoder; fuzzed by `qpack_fuzz`.
Footprint gate: `qpack_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9204.md`.

## Files
- `include/vtr/qpack/static_table.hpp`: `field_line`, the static table, `table_match` and
  `find_static`.
- `include/vtr/qpack/table.hpp`: `dynamic_table`, `entry_size`.
- `include/vtr/qpack/decoder.hpp`: `decoder`, `decode_output`, `decoded`, `decoder_stats`.
- `include/vtr/qpack/encoder.hpp`: `encoder`, `indexing`, `section_record`, `written`,
  `encoder_stats`.
- `include/vtr/qpack/error.hpp`: `error` and `error_code`.
- `src/table.cpp`: the dynamic table.
- `src/decoder.cpp`: encoder instructions, section prefixes and field lines.
- `src/encoder.cpp`: the table policy, field lines, prefixes and decoder instructions.

## Ownership, cancellation, allocation

Nothing allocates or suspends. The caller owns every buffer: the table's bytes and slots
(which must outlive the table), the decoder's scratch, the encoder's section records,
and the output spans. A decoded line's name and value point into `out_bytes` (a
literal), the static table, or the dynamic table (an entry: valid until the next
`on_encoder_stream`, which may evict or move it). Cancellation is the caller's: for a
stream whose reset it read or whose reading it abandoned before every section was
decoded, a section seen or not (RFC 9204 2.2.2.2), it writes a Stream Cancellation
(`decoder::stream_cancellation`); the encoder drops a cancelled stream's records when the
peer's cancellation arrives.

### Errors

Nothing throws; every function is `noexcept`. Each failure is a peer's input (decision
0096 item 4.3), returned as `qpack::error`: `decompression_failed`,
`encoder_stream_error` and `decoder_stream_error`, whose `error_code` is the HTTP/3 code
the caller closes the connection with. After an error the object's state is unspecified
and the connection closes. A blocked section and a section whose lines do not fit the
output are outcomes (`decoded::blocked`, `decoded::overflow`), not errors. There is no
conversion boundary.

## Limits and frames

No fixed limit (decision 0124): the dynamic table's maximum capacity is the size of the
caller's storage, and the encoder's unacknowledged sections are bounded by its records
span. Integers are 62-bit (RFC 9204 4.1.1). A partial encoder instruction the decoder
leaves unconsumed is at most `decoder::max_partial(capacity)` octets. No coroutines.

## Known hazards

The decoder's bounds above hold for any input, and the fuzz target checks the partial
instruction bound and that an encoder and its mirror decoder agree on every section. What
the caller must do:

- **The encoder's buffers are not checked.** `encode` writes through two pointers, each
  of which must have `encoder::max_line_size(name, value)` octets free, and `end_section`
  writes up to `encoder::max_prefix_size`. A caller that encodes a header of any size
  without that check overruns its buffer.
- **A decoded field may point into the table.** A line that refers to a dynamic entry
  gets the entry's bytes, which the next `on_encoder_stream` can move or evict; a field
  kept past that call reads other bytes, and nothing tells. Copy what is kept longer.
- **The blocked streams are the caller's to count.** `decode` answers `blocked` each time
  and counts nothing; RFC 9204 2.2.1 requires closing with `decompression_failed` when
  more streams block than SETTINGS_QPACK_BLOCKED_STREAMS allows.
- **The encoder inserts by default.** `indexing::incremental` is the default, so a secret
  (a cookie, an `authorization`) passed without `indexing::never` goes into the table,
  where a matching guess makes a smaller section (RFC 9204 7.1).

## Not supported

- The encoder inserts with static name references or literal names only: never with a
  dynamic name reference or Duplicate (both decoded).
- A Required Insert Count larger than the section needs is refused (RFC 9204 2.2.1
  allows either).
- Prepared (compile-time) QPACK sections (decision 0028's open sub-item).

## Verification

- `qpack_test` (21 cases): RFC 9204 Appendix B decoded, B.1 and B.2 encoded byte for byte;
  a static lookup against a walk over the table, for every name, near name and value;
  every prefix, index and literal error, evicted entries, a lowered capacity's evictions,
  a post-base name reference, each literal form's never-indexed bit reported; the table's
  lowercasing; encoder- and decoder-stream errors; partial instructions; blocked sections;
  lines past the output; the encoder's policy (never indexed, the insert share, the
  blocked-stream limit, pinned entries, acknowledged or not, unacknowledged entries, full
  records); the fuzz oracle.
- `qpack_qifs_test` (3 cases): the qifs offline-interop corpus (decision 0125 item 12;
  vendored NetBSD encodings in `tests/qifs`, MIT; the whole corpus when installed by
  `tools/interop/fetch-qifs.sh`): every encoder's files decoded and compared, every QIF
  round-tripped through ours at five settings, the error files.
- `qpack_fuzz`: decoder input, decoder-stream input to an encoder, and the round trip.
- Mutations: `tests/mutations.json`.

## Benchmarks

First numbers, from `qpack_bench` (`tools/bench/collect.py --runs 5`, the fastest median
of 5 runs): Intel Core i7-4810MQ at 2.80 GHz, 8 hardware threads, Clang 20.1.2, optimized,
not pinned, under the machine lock with the 1-minute load average 0.01 to 0.35.

| Benchmark | ns/op |
|---|---|
| decode a 10-field browser request, static table and literals | 1225.8 |
| decode the same request once its fields are in the dynamic table | 111.1 |
| encode a 6-field response with a 4 KiB dynamic table | 437.3 |

With the fields in the dynamic table the section is ten one-octet references, and nothing
is Huffman-decoded.
