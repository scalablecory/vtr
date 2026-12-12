# color

Status: experimental (0.1.0). Decision 0033.

Typed color values, spaces as compile-time tags, conversions planned at compile time,
and every lossy step (chromatic adaptation, gamut mapping, clipping, quantization) named
by the caller. Header-only, freestanding, no allocation; the math is `fmath` (double
precision, constexpr), so conversions run in constant evaluation too.

- RGB, XYZ, Lab, Luv, Oklab and their polar forms, under named whites;
- conversions fused into the fewest steps at compile time, with chromatic adaptation
  named when whites differ;
- color differences (Delta E 76, 94, 2000, Oklab);
- gamut checks, clipping and CSS Color 4 gamut mapping;
- packed pixel formats and quantization;
- interpolation along CSS Color 4 hue arcs;
- video Y'CbCr and code values, and BT.2100 HDR (PQ and HLG).

```cpp
#include <vtr/color/color.hpp>
namespace c = vtr::color;

c::color<c::srgb> brand{0.12f, 0.47f, 0.71f};               // 12 bytes, nothing else
auto ok  = c::convert<c::oklch>(brand);                     // same white: just convert
auto lab = c::convert<c::lab<c::d50>>(brand, c::bradford{}); // other white: name the CAT
auto px  = c::encode<c::b8g8r8x8>(c::gamut_map<c::srgb>(c::color<c::display_p3>{0.1f, 0.9f, 0.2f}));
```

## API entry points
- `space.hpp`: `color<Space, T>` (`T` float or double), `color_cast`; whites `d65`, `d50`,
  `aces_white`; transfers `srgb_transfer`, `gamma_transfer<G>`, `bt709_transfer`,
  `bt2020_transfer`, `linear_transfer`; RGB definitions and `rgb<D>`, `rgb_linear<D>`
  with aliases `srgb`, `srgb_linear`, `rec709`(`_linear`), `display_p3`(`_linear`),
  `rec2020`(`_linear`), `adobe_rgb`(`_linear`), `acescg`; `xyz<W>`, `xyy<W>`, `lab<W>`,
  `lch<W>`, `luv<W>`, `oklab`, `oklch`; `rgb_to_xyz_matrix<D>()`; nominal ranges
  `rgb_max<S>` and `linear_max<D>()` (a definition may set `linear_max`); concepts
  `color_space`, `rgb_space`, `unit_rgb_space`, `polar_space`, `white_point`,
  `rgb_definition`.
- `convert.hpp`: `convert<Dst>(c)`, `convert<Dst>(c, method)`, `transform<Src, Dst, T, A>`
  (`apply` over spans), adaptation methods `bradford`, `cat02`, `cat16`, `von_kries`,
  `xyz_scaling` and `adaptation_matrix<A, From, To>()`; `convertible<Src, Dst>`,
  `plan_length`, `adapted_plan_length`.
- `difference.hpp`: `delta_e_76`, `delta_e_94` (`graphic_arts`, `textiles`),
  `delta_e_2000`, `delta_e_ok`.
- `gamut.hpp`: `in_gamut`, `clip` (against `[0, rgb_max<S>]`), `gamut_map<Dst>` (CSS
  Color 4, with the destination's own white for HDR).
- `format.hpp`: `packed_format`, `r5g6b5`, `r8g8b8`, `r8g8b8a8`, `b8g8r8a8`, `b8g8r8x8`,
  `r10g10b10a2`; `encode`, `decode`, `decode_alpha`, `store`, `load`, `encode_row`,
  `decode_row` (unit-range spaces only); `quantize_unorm`, `dequantize_unorm` (0 to 32
  bits).
- `interpolate.hpp`: `mix` (component-wise, or with a `hue_arc` in polar spaces).
- `signal.hpp` (video): `ycbcr<Rgb, K>` over an encoded R'G'B' space, luma coefficients
  `bt601_luma`, `bt709_luma`, `bt2020_luma`, `luma_from_primaries<D>`; R'G'B' spaces
  `bt601_625`, `bt601_525`, and display-referred (BT.1886) `rec709_display`,
  `rec2020_display`; aliases `ycbcr_bt601_625`, `ycbcr_bt601_525`, `ycbcr_bt709`,
  `ycbcr_bt2020`, `ycbcr_bt709_display`, `ycbcr_bt2020_display`, `sycc` (JPEG/JFIF); `quantize_signal<Bits, signal_range>` and
  `dequantize_signal` (8 to 16 bits, narrow or full range); concepts `ycbcr_space`,
  `signal_space`.
- `hdr.hpp` (BT.2100): `pq_eotf`, `pq_inverse_eotf` (cd/m^2), `pq_transfer<WhiteNits>`,
  `hlg_transfer`; spaces `rec2100_pq`, `rec2100_linear` (display light, 1 = 203 cd/m^2),
  `rec2100_hlg`, `rec2100_hlg_scene` (scene light, 1 = peak); `hlg_ootf`,
  `hlg_inverse_ootf`, `hlg_system_gamma`; `hdr_reference_white_nits`, `pq_peak_nits`.

How conversion works: every space names a parent and one step to it (a matrix, or a
pair of functions); the roots are `xyz<W>`. `convert<Dst>` climbs from the source to the
nearest space the destination descends from and walks down; consecutive matrices are
multiplied at compile time (sRGB to Display P3 is decode, one matrix, encode; Lab to
LCh does not go through XYZ). Spaces under different whites share no ancestor, so
`convert` refuses them with a `static_assert` naming the fix; `convert<Dst>(c, method)`
goes through both roots with the adaptation matrix between them, fused with its
neighbours.

A custom RGB space is a struct with `red`, `green`, `blue` chromaticities, `white` and
`transfer` (and optionally `linear_max`, the top of its linear range, infinity for
scene-linear spaces); a custom white is a struct with `xy`. Whites are compared by type,
not by value: a custom white with D65's chromaticity is still another white, and its
spaces reach D65 spaces only through an adaptation (which is then the identity up to
rounding). Use `d65` itself to share D65.

Example: `examples/palette.cpp` (a color in several spaces, an Oklch gradient, CIEDE2000,
gamut mapping against clipping, UEFI GOP bytes).

Untrusted input: none (numbers, not bytes; `load` and `decode` accept every bit pattern)
Footprint gate: `color_footprint`

## Files

- `include/vtr/color/color.hpp`: includes every part; each can also be included alone.
- `include/vtr/color/space.hpp`: color values, `mat3`, whites, transfers, RGB
  definitions and the spaces, as compile-time tags with a parent and one step.
- `include/vtr/color/convert.hpp`: the conversion planner and the chromatic adaptation
  methods.
- `include/vtr/color/difference.hpp`: the Delta E formulas.
- `include/vtr/color/gamut.hpp`: `in_gamut`, `clip`, `gamut_map`.
- `include/vtr/color/format.hpp`: packed pixel formats, quantization, row encoding.
- `include/vtr/color/interpolate.hpp`: `mix` and the hue arcs.
- `include/vtr/color/signal.hpp`: Y'CbCr spaces, luma coefficients, video R'G'B' spaces
  and code values.
- `include/vtr/color/hdr.hpp`: PQ and HLG transfers, the BT.2100 spaces and the HLG
  OOTF.

## Not supported
Runtime descriptors and processors (ICC profiles, measured displays); constant-luminance
Y'CbCr (BT.2020 CL) and ICtCp; chroma subsampling and siting (signals are 4:4:4); HDR
tone mapping (BT.2390 EETF) and the HLG OOTF's black lift (display black is taken as 0);
color appearance models (CIECAM02, CAM16 beyond its adaptation matrix);
spectral data; alpha as part of a color (formats take it separately) and premultiplied
alpha; SIMD or float-only fast paths; floating-point pixel formats (half floats).

## Ownership, cancellation, allocation
Values only; no allocation, no state. `transform::apply`, `encode_row` and `decode_row`
write only into the caller's spans, and refuse (return false, writing nothing) when the
output is too short. `transform::apply` also refuses input and output spans that
overlap (in-place conversion included): convert into a separate buffer.

## Limits and frames
- `gamut_map` runs at most 64 halvings of chroma (`gamut_map_max_steps`); finite inputs
  need about 13.
- Every conversion is a fixed sequence of steps (`plan_length`, at most one per space on
  the path); nothing loops on input values except inside `fmath` (bounded there).
- `float` colors are converted in double and rounded once; `T` is float or double only.

## Known hazards
- **BT.709's printed constants are discontinuous.** `bt709_transfer` uses alpha 1.099
  and beta 0.018 as printed; the curve steps from 0.081 to 0.0812 at beta, so codes in
  [0.081, 0.0812) decode below beta and do not survive a round trip. `bt2020_transfer`
  uses BT.2020's exact constants and has no step.
- **`rec709`, `rec2020` and their Y'CbCr decode to scene light.** Their transfers are
  the camera OETFs' inverses. To show video, take the same numbers as `rec709_display` /
  `ycbcr_bt709_display` (BT.1886, what a studio display shows); converting `rec709`
  straight to `srgb` leaves out BT.709's end-to-end gamma and looks washed out.
- **Out-of-range values pass through conversion.** That is deliberate (no silent
  gamut mapping), but code that stores to an integer format must `clip` or `gamut_map`
  first; `encode` saturates per channel, which shifts hue.
- **Nominal ranges are per space.** `in_gamut` and `clip` use `[0, rgb_max<S>]`:
  `rec2100_linear` goes to 49.3 (PQ's 10000 cd/m^2), `acescg` has no upper bound.
  Unorm formats take only unit-range spaces (`unit_rgb_space`), so HDR linear light
  must be encoded (to `rec2100_pq`) before it is stored.
- **`gamut_map` works under D65.** Source and destination must share Oklch's white;
  for a D50 or ACES-white source, convert with an adaptation first.
- **Hue at zero chroma is 0, not missing.** Conversions to LCh and Oklch give hue 0
  for an achromatic color; `mix` treats only NaN as a missing hue, so set the hue of an
  achromatic endpoint to NaN to interpolate as CSS does.
- **BT.601's luma coefficients do not match its own primaries.** 0.299 and 0.114 come
  from the 1953 NTSC primaries and illuminant C; SMPTE C and EBU material has Kr near
  0.212. Interoperable signals use the printed values (`bt601_luma`), so Y' is not the
  luminance of those primaries; `luma_from_primaries<D>` gives the derived ones.
- **Y'CbCr is a signal, not a perceptual space.** It is a matrix over gamma-encoded
  values: averaging or subsampling its chroma is not the same as doing so in light.
- **HDR spaces are relative by convention.** `rec2100_pq` puts 203 cd/m^2 at 1, so sRGB
  white converts to PQ reference white and PQ's peak is 49.3; HDR values above 1 pass
  through to SDR spaces unclipped (no tone mapping). `rec2100_hlg` is scene light:
  converting it straight to a display space skips the OOTF, as `rec709` does; use
  `hlg_ootf` for display light.
- **HLG system gamma steps at 400 and 2000 cd/m^2**, where BT.2100's formula hands over
  to BT.2390's extension: downward at 400 (1.0441 just below, 1.0329 at 400, so a
  slightly brighter display gets a lower gamma) and upward at 2000 (1.326 against 1.333).
  NaN in any component of an OOTF's input makes every component of its output NaN.
- **PQ below c1^m2 (about 7.3e-7) is 0.** ST 2084 maps 0 cd/m^2 to that code, so tiny
  linear values round-trip to 0 at that scale.
- **PQ above 1 is this library's extension.** ST 2084 stops at 1 (its formula diverges
  at 1.99); signals above 1 and light above 10000 cd/m^2 continue along the tangent at
  the peak, so they stay finite and invertible, but they are not standard PQ.
- **xyY cannot hold imaginary colors with X + Y + Z = 0.** Y is kept and the
  chromaticity becomes the white's; X and Z are lost.
- **Narrow-range codes outside 16-235 (16-240 chroma) decode outside [0, 1].** That
  keeps footroom and headroom; `clip` before treating them as display values.

## Verification
`tests/color_test.cpp` (`color_test`):
- every space's coordinates for sRGB inputs (primaries, an orange, a dark color, one out
  of gamut) against `tests/reference.py` (mpmath, 60 digits, an independent
  implementation), to 1e-12 or better;
- published values: the IEC 61966-2-1 sRGB matrix and BT.2020 luma at their printed
  precision, Ottosson's XYZ-to-Oklab table, CSS Color 4's lab() for sRGB red, the
  Bradford D65-to-D50 matrix, and Sharma, Wu and Dalal's 34 CIEDE2000 pairs (to their
  four decimals, both orders);
- round trips from sRGB through each space and back (one hop out, one back; not every
  pair of spaces directly) and through D50 with CAT16, inside and outside the gamut,
  black and white included; white to white under every adaptation method; custom RGB
  definitions and whites only through the NTSC 1953 / illuminant C definition;
- plan lengths (fusion and early meeting) and refused conversions, at compile time;
  conversions in constant evaluation; float results equal to the rounded double result;
- quantization ties to even, saturation and NaN; every 8-bit code and every r5g6b5 word
  decodes and re-encodes to itself; byte order; short buffers refused;
- gamut mapping: results in gamut, lightness within a JND, never further than clipping
  plus a JND, white and black ends, and termination on infinite and NaN chroma;
- CSS hue arcs, wrapped hues and missing hues;
- Y'CbCr: BT.709 and BT.2020 values against the reference (the standards' equations,
  not a matrix inverse), the published colour bars (BT.601 8-bit, SMPTE RP 219 BT.709
  8- and 10-bit, JFIF full range), BT.601's coefficients derived from the 1953 NTSC
  primaries; every 8-bit code, every 10-bit narrow code and every seventh 16-bit code
  round-trips; timing codes excluded; NaN; ties rounded up;
- HDR: PQ and HLG against the reference, BT.2408's anchors (PQ 58% for 203 cd/m^2, HLG
  75% shown at 203 cd/m^2 on a 1000 cd/m^2 display), HLG continuity at 1/12, system
  gamma, OOTF and its inverse at four peaks, HLG to PQ transcoding;
- the review of 2026-12-09 (one test case per finding): nominal ranges and HDR gamut
  mapping, exact hue wrapping up to the largest double, PQ beyond 1, xyY of imaginary
  colors, overlapping spans refused, non-positive display peaks, unorm at 0 and 32
  bits, BT.1886 display decoding.

## Performance
`benchmarks/color_bench.cpp` (`color_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2. Per color:

| Conversion | ns |
|---|---|
| srgb -> srgb_linear (float) | 323.0 |
| srgb -> display_p3 (decode, matrix, encode) | 693.8 |
| srgb -> oklch | 1185.7 |
| srgb -> lab<d50> (Bradford) | 637.3 |
| delta_e_2000 | 4029.7 |
| gamut_map display_p3 -> srgb (out of gamut) | 17896.1 |
| encode b8g8r8x8 + store | 24.2 |
| ycbcr_bt709 10-bit narrow -> srgb (dequantize, matrix, decode, encode) | 744.6 |
| sycc 8-bit full <- srgb (matrix, quantize) | 23.8 |
| rec2100_pq -> srgb (PQ EOTF, matrix, sRGB OETF) | 1199.6 |
| hlg -> pq transcode (OETF^-1, OOTF, PQ) | 1070.1 |

The transfer functions dominate (fmath's correctly evaluated `pow`, `exp` and `log`): the
paths without one (quantizing, packing) take tens of nanoseconds. Per-pixel work on
images wants lookup tables for 8- and 10-bit inputs, which the library does not build yet.
