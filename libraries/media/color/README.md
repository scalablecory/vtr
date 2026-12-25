# color

Status: experimental (0.1.0). Decision 0033.

Names: target `vtr::color`, include `<vtr/color/...>`, namespace `vtr::color`.

Typed color values, spaces as compile-time tags, conversions planned at compile time,
and every lossy step (chromatic adaptation, gamut mapping, clipping, quantization) named
by the caller. Header-only, freestanding, no allocation; the math is `fmath` (double
precision, constexpr), so conversions run in constant evaluation too. It is not a color
management system: it reads no ICC profiles. [USAGE.md](USAGE.md) shows it in use.

- RGB, XYZ, Lab, Luv, Oklab and their polar forms, under named whites;
- conversions fused into the fewest steps at compile time, with chromatic adaptation
  named when whites differ;
- color differences (Delta E 76, 94, 2000, Oklab);
- gamut checks, clipping and CSS Color 4 gamut mapping;
- packed pixel formats and quantization;
- interpolation along CSS Color 4 hue arcs;
- video Y'CbCr and code values, and BT.2100 HDR (PQ and HLG);
- `#rrggbb` text in and out, and `0x1f78b5_srgb` literals;
- WCAG contrast, colors as the color blind see them, and the strongest chroma at a hue.

```cpp
#include <vtr/color/color.hpp>
namespace c = vtr::color;

c::color<c::srgb> brand{0.12f, 0.47f, 0.71f};               // 12 bytes, nothing else
auto ok  = c::convert<c::oklch>(brand);                     // same white: just convert
auto lab = c::convert<c::lab<c::d50>>(brand, c::bradford{}); // other white: name the CAT
auto px  = c::encode<c::b8g8r8x8>(c::gamut_map<c::srgb>(c::color<c::display_p3>{0.1f, 0.9f, 0.2f}));
```

API (each header's comments are the reference; `vtr/color/color.hpp` includes these
eight): `vtr/color/space.hpp` (`color<Space, T>`, the whites, transfers, RGB definitions
and spaces), `convert.hpp` (`convert`, `transform`, the adaptation methods),
`difference.hpp` (the Delta E formulas), `gamut.hpp` (`in_gamut`, `clip`, `gamut_map`),
`format.hpp` (packed formats, `encode`, `decode`, quantization), `interpolate.hpp`
(`mix`), `signal.hpp` (Y'CbCr and code values), `hdr.hpp` (PQ and HLG). Four more are
included by name, so a program without them compiles nothing of them: `hex.hpp` (`to_hex`,
`parse_hex`, `parse_hex_code`, the `_srgb` literal), `contrast.hpp` (`contrast`,
`luminance`), `vision.hpp` (`simulate`, `vision_matrix`), `gamut_edge.hpp` (`max_chroma`).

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

Examples: `examples/color_first.cpp` (a blend in sRGB and in Oklch),
`examples/color_picture.cpp` (the two blends as an SVG picture),
`examples/color_tints.cpp` (a brand color's tints), `examples/color_chart.cpp` (chart
colors of one strength, and what gamut mapping does), `examples/color_text.cpp`
(readable text),
`examples/color_panel.cpp` (a custom RGB space, a table of pixels at compile time),
`examples/color_lab.cpp` (chromatic adaptation).

Untrusted input: color text (`parse_hex`), fuzzed by `color_hex_fuzz`; `load` and `decode`
accept every bit pattern.
Footprint gate: `color_footprint`.

## Files

- `include/vtr/color/color.hpp`: includes every part but `hex.hpp`, `contrast.hpp`,
  `vision.hpp` and `gamut_edge.hpp`; each can also be included alone.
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
- `include/vtr/color/hex.hpp`: `#rrggbb` text and the `_srgb` literal, on `charconv`.
- `include/vtr/color/contrast.hpp`: WCAG 2's relative luminance and contrast ratio.
- `include/vtr/color/vision.hpp`: protan, deutan and tritan vision simulated, with the
  published matrices.
- `include/vtr/color/gamut_edge.hpp`: the largest chroma an RGB space shows at a lightness
  and hue.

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
- `max_chroma` runs at most 15 steps out and 12 halvings.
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
- **A simulated vision is an average, and tritan's is an approximation.** The authors of
  the matrices validated protan and deutan vision with observers, not tritan. Two colors
  that stay apart in the simulation are a good sign, not a proof for every person.
- **`max_chroma` stops where the gamut first ends.** Near blue the edge bends in: at the
  lightness and hue of `#0000ff` it gives 0.266, though the blue itself has 0.313
  ([why](../../../research/blue-edge-in-oklch.md)).
- **A grey has a hue, and `mix` uses it.** Conversion to LCh gives an achromatic color
  hue 0; to Oklch it leaves greys and white a chroma of a few 1e-8 and hue 89.88. `mix`
  treats only NaN as a missing hue, so set the hue of an achromatic endpoint to NaN to
  interpolate as CSS does.
- **The last digits depend on the compiler's flags.** The library is headers, compiled
  with the caller's flags. Built with `-ffp-contract=off`, as vtr's targets are, results
  are the same with and without FMA instructions; a caller's target does not inherit that
  flag, and where it has FMA (`-march=haswell`, say; baseline x86-64 has not), GCC's
  default changes a `double` result in its last digits.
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

## Not supported
CSS color syntax beyond `#rgb` and `#rrggbb` (`rgb()`, `oklch()`, an alpha channel) and
named colors; the APCA contrast (its license allows web content only); runtime descriptors
and processors (ICC profiles, measured displays); constant-luminance Y'CbCr (BT.2020 CL)
and ICtCp; chroma subsampling and siting (signals are 4:4:4); HDR tone mapping (BT.2390
EETF) and the HLG OOTF's black lift (display black is taken as 0); color appearance models
(CIECAM02, CAM16 beyond its adaptation matrix); spectral data; alpha as part of a color
(formats take it separately) and premultiplied alpha; lookup tables, SIMD or float-only
fast paths; floating-point pixel formats (half floats).

## Verification
`color_test` checks every space's coordinates against an independent mpmath reference
(`tests/reference.py`) to 1e-12 or better, and the published values of the standards
(the sRGB matrix, Oklab, CIEDE2000's 34 pairs, the colour bars, BT.2408's HDR anchors).
It also covers round trips through every space and adaptation, compile-time plans and
refusals, constant evaluation, quantization and every 8-bit and r5g6b5 code, gamut
mapping, hue arcs, Y'CbCr code values, and PQ and HLG. `color_eye_test` (17 cases) checks
contrast against WCAG's published ratios, the vision matrices against the authors' table,
and the gamut edge against the conversion it searches; `color_hex_test` (8 cases) and
`color_hex_fuzz` the text form. Per-test evidence is in `tests/README.md`, mutations in
`tests/mutations.json`.

## Benchmarks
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
