# Changelog: field-coding

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0125 item 1): the prefix integers, string literals and Huffman
  code moved out of `http2`'s HPACK, so that QPACK shares them. Integers gain QPACK's
  62-bit width beside HPACK's 32-bit one, and literals take any prefix with the H bit
  above it. The Huffman decoder's code and its tests are HPACK's, moved unchanged.
