# color tests

The evidence behind the Verification summary in `../README.md`. The component has no
`mutations.json` yet.

## color_test

`tests/color_test.cpp`:

- Every space's coordinates for sRGB inputs (primaries, an orange, a dark color, one out
  of gamut) against `tests/reference.py` (mpmath, 60 digits, an independent
  implementation), to 1e-12 or better.
- Published values: the IEC 61966-2-1 sRGB matrix and BT.2020 luma at their printed
  precision, Ottosson's XYZ-to-Oklab table, CSS Color 4's lab() for sRGB red, the
  Bradford D65-to-D50 matrix, and Sharma, Wu and Dalal's 34 CIEDE2000 pairs (to their
  four decimals, both orders).
- Round trips from sRGB through each space and back (one hop out, one back; not every
  pair of spaces directly) and through D50 with CAT16, inside and outside the gamut,
  black and white included; white to white under every adaptation method; custom RGB
  definitions and whites only through the NTSC 1953 / illuminant C definition.
- Plan lengths (fusion and early meeting) and refused conversions, at compile time;
  conversions in constant evaluation; float results equal to the rounded double result.
- Quantization ties to even, saturation and NaN; every 8-bit code and every r5g6b5 word
  decodes and re-encodes to itself; byte order; short buffers refused.
- Gamut mapping: results in gamut, lightness within a JND, never further than clipping
  plus a JND, white and black ends, and termination on infinite and NaN chroma.
- CSS hue arcs, wrapped hues and missing hues.
- Y'CbCr: BT.709 and BT.2020 values against the reference (the standards' equations, not
  a matrix inverse), the published colour bars (BT.601 8-bit, SMPTE RP 219 BT.709 8- and
  10-bit, JFIF full range), BT.601's coefficients derived from the 1953 NTSC primaries;
  every 8-bit code, every 10-bit narrow code and every seventh 16-bit code round-trips;
  timing codes excluded; NaN; ties rounded up.
- HDR: PQ and HLG against the reference, BT.2408's anchors (PQ 58% for 203 cd/m^2, HLG
  75% shown at 203 cd/m^2 on a 1000 cd/m^2 display), HLG continuity at 1/12, system
  gamma, OOTF and its inverse at four peaks, HLG to PQ transcoding.
- One case per finding of a review: nominal ranges and HDR gamut mapping, exact hue
  wrapping up to the largest double, PQ beyond 1, xyY of imaginary colors, overlapping
  spans refused, non-positive display peaks, unorm at 0 and 32 bits, BT.1886 display
  decoding.
