# Changelog: field-coding

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: `name_index`, a static table's entries by the length of their names, for HPACK's
  and QPACK's lookups.
- Usage guide unchanged: the index is for the two libraries that have a static table.
- `writer`, `read_integer` and `read_text`, in `vtr/field_coding/writer.hpp` (decision
  0255): integers and texts written one after another into a span that nothing leaves, and
  read one after another; `describe` for both kinds of error. The calls below them are as
  they were. The usage guide is written around the three.
- A usage guide, `USAGE.md`, with two programs that a test runs, `field_coding_first` and
  `field_coding_write`, which replace `field_coding_example`. The README's sample no
  longer overwrites the octets that its literal is a view into. Known hazards (README),
  stated for the first time: "The encoders write to a pointer and check no room", "An
  integer's prefix is the caller's to keep at 1 to 8 bits", "`read_string` returns a view
  into its input", "`decode_string` returns a length that may be more than `out` holds".
- The Huffman decoder finds codes of up to 8 bits in a table of 512 bytes, and refills its
  bits only when they run out. What it accepts, refuses and writes is unchanged.

- First version (decision 0125 item 1): the prefix integers, string literals and Huffman
  code moved out of `http2`'s HPACK, so that QPACK shares them. Integers gain QPACK's
  62-bit width beside HPACK's 32-bit one, and literals take any prefix with the H bit
  above it. The Huffman decoder's code and its tests are HPACK's, moved unchanged.
