# Changelog: qpack

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `find_static` compares the names of the right length, not all 99: a small HTTP/3 answer
  takes 1,300 instructions fewer (29,500 before, on x86-64 with AES-NI). What it finds is
  the same.
- Usage guide unchanged: no call and no octet differs.
- Fixed: the encoder evicted an entry whose insertion the decoder had not acknowledged
  when no section referenced it (RFC 9204 2.1.1 MUST): an insert now evicts only entries
  below the Known Received Count. `qpack_test` "qpack encoder: an entry whose insertion is
  not acknowledged is never evicted". A case keeps the section pin's check needed beside
  it: "qpack encoder: an acknowledged entry an unacknowledged section references is never
  evicted".
- Added: `decode_output::never_indexed`, an optional span the decoder sets to each kept
  line's never-indexed (N) bit (RFC 9204 4.5.4 to 4.5.6), false for an indexed line; an
  intermediary needs it to forward such a line as a literal. Empty by default: the
  decoder then writes none.
- Added: `decoder::required_insert_count`, a section's Required Insert Count from its
  prefix alone, so that a caller waits for the inserts before it takes an output.
- Usage guide unchanged: its examples never fill the table, nor hold a blocked section.

- Tests: a lowered capacity's evictions (RFC 9204 3.2.2, 4.3.1) and a literal with a
  post-base name reference (4.5.5), two `qpack_test` cases.

- A usage guide, `USAGE.md`, with three tested examples (`qpack_first`, `qpack_blocked`,
  `qpack_refused`); graded an informed demo. `qpack_example` is gone: `qpack_first` does
  what it did and carries the footprint gate. Known hazards, written from the guide's
  readers: "The encoder's buffers are not checked.", "A decoded field may point into the
  table.", "The blocked streams are the
  caller's to count." and "The encoder inserts by default."

- First version (decision 0125 items 2, 3 and 12): RFC 9204's static and dynamic
  tables, a decoder (encoder instructions, field sections with blocked sections, decoder
  instructions) and an encoder (the table policy, field lines and prefixes, decoder
  instructions), over caller storage; tested against Appendix B and the qifs corpus.
