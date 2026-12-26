# Changelog: color

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Four headers that a program includes by name: `hex.hpp` (`to_hex`, `parse_hex`, the
  `_srgb` literal, on `charconv`), `contrast.hpp` (WCAG 2's ratio), `vision.hpp` (protan,
  deutan and tritan vision) and `gamut_edge.hpp` (`max_chroma`). `color.hpp` does not
  include them. New hazards: "A simulated vision is an average, and tritan's is an
  approximation" and "`max_chroma` stops where the gamut first ends". The usage guide's
  examples use the text form and `contrast`.
- The words on `max_chroma` say what it always gave: the chroma at which the way out from
  grey first leaves the gamut, which beside pure blue is not the largest.
  Usage guide unchanged: comments alone, and the guide does not use it.
- `USAGE.md`, the usage guide, with seven examples whose output is tested; they replace
  the example `palette.cpp`. The README has the common sections, and names the text forms
  and the contrast ratio under "Not supported"; its hazard on hue is corrected and
  renamed (a grey has a hue, and `mix` uses it), and one is new (the last digits depend on
  the compiler's flags).
- M3 review: `pq_eotf(NaN)` and the HLG OOTFs propagate NaN to every component
  (M3T-18); the README's HLG gamma hazard names the downward step at 400 (M3T-17).
- Experimental (decision 0033): `color<Space, T>` values; RGB spaces from
  primaries, white and transfer (sRGB, Rec. 709, Display P3, Rec. 2020, Adobe RGB,
  ACEScg, custom); XYZ, xyY, Lab, LCh, Luv per white; Oklab and Oklch; conversions
  planned at compile time with fused matrices; explicit chromatic adaptation (Bradford,
  CAT02, CAT16, von Kries, XYZ scaling); Delta E 76, 94, 2000 and OK; clip, in_gamut
  and CSS Color 4 gamut mapping; packed formats with round-to-even quantization;
  interpolation with CSS hue arcs; bulk transforms.
- Video signals (`signal.hpp`): Y'CbCr for BT.601 (525 and 625), BT.709, BT.2020 NCL and
  sYCC; 8- to 16-bit codes in narrow or full range; display-referred (BT.1886)
  `rec709_display`, `rec2020_display` and their Y'CbCr.
- HDR (`hdr.hpp`): BT.2100 PQ and HLG, `rec2100_pq` and `rec2100_hlg`, the HLG OOTF.
- Per-space nominal ranges (`rgb_max`, `unit_rgb_space`) for gamut tests, clipping,
  gamut mapping and pixel formats.
