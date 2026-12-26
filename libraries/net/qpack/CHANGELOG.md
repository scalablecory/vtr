# Changelog: qpack

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
