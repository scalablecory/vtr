# Changelog: qr

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- QR codes (ISO/IEC 18004:2015, Model 2) in one byte-mode segment, levels L to H, versions
  1 to 40, the mask the penalty rules choose or one given: `qr::encode<MaxVersion>` at run
  time, with no heap, and `qr::fixed<"text">` built at compile time.
- The usage guide, with `examples/qr_first.cpp` and `examples/qr_lease.cpp`.
- A symbol type bounded below version 7 links no version information's code (it has none to
  draw).
Usage guide unchanged: the bound's choice and the encoder's calls are as they were.
- `qr::modules` and `symbol::view()`: a symbol's modules seen apart from its version
  bound, for a drawer of symbols of several bounds (canvas's scan code corner).
Usage guide unchanged: a drawer of one symbol type reads the symbol itself, as the guide's
examples do.
