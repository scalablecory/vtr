# color

Status: experimental (0.1.0). Decision 0033 (proposed).

Typed color values, spaces as compile-time tags, conversions planned at compile time,
and every lossy step (chromatic adaptation, gamut mapping, clipping, quantization) named
by the caller. Header-only, freestanding, no allocation; the math is `fmath` (double
precision, constexpr), so conversions run in constant evaluation too.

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
  with aliases `srgb`, `srgb_linear`, `rec709`, `display_p3`(`_linear`),
  `rec2020`(`_linear`), `adobe_rgb`(`_linear`), `acescg`; `xyz<W>`, `xyy<W>`, `lab<W>`,
  `lch<W>`, `luv<W>`, `oklab`, `oklch`; `rgb_to_xyz_matrix<D>()`; concepts
  `color_space`, `rgb_space`, `polar_space`, `white_point`, `rgb_definition`.
- `convert.hpp`: `convert<Dst>(c)`, `convert<Dst>(c, method)`, `transform<Src, Dst, T, A>`
  (`apply` over spans), adaptation methods `bradford`, `cat02`, `cat16`, `von_kries`,
  `xyz_scaling` and `adaptation_matrix<A, From, To>()`; `convertible<Src, Dst>`,
  `plan_length`, `adapted_plan_length`.
- `difference.hpp`: `delta_e_76`, `delta_e_94` (`graphic_arts`, `textiles`),
  `delta_e_2000`, `delta_e_ok`.
- `gamut.hpp`: `in_gamut`, `clip`, `gamut_map<Dst>` (CSS Color 4).
- `format.hpp`: `packed_format`, `r5g6b5`, `r8g8b8`, `r8g8b8a8`, `b8g8r8a8`, `b8g8r8x8`,
  `r10g10b10a2`; `encode`, `decode`, `decode_alpha`, `store`, `load`, `encode_row`,
  `decode_row`; `quantize_unorm`, `dequantize_unorm`.
- `interpolate.hpp`: `mix` (component-wise, or with a `hue_arc` in polar spaces).

How conversion works: every space names a parent and one step to it (a matrix, or a
pair of functions); the roots are `xyz<W>`. `convert<Dst>` climbs from the source to the
nearest space the destination descends from and walks down; consecutive matrices are
multiplied at compile time (sRGB to Display P3 is decode, one matrix, encode; Lab to
LCh does not go through XYZ). Spaces under different whites share no ancestor, so
`convert` refuses them with a `static_assert` naming the fix; `convert<Dst>(c, method)`
goes through both roots with the adaptation matrix between them, fused with its
neighbours.

A custom RGB space is a struct with `red`, `green`, `blue` chromaticities, `white` and
`transfer`; a custom white is a struct with `xy`.

Example: `examples/palette.cpp` (a color in several spaces, an Oklch gradient, CIEDE2000,
gamut mapping against clipping, UEFI GOP bytes).

Untrusted input: none (numbers, not bytes; `load` and `decode` accept every bit pattern)
Footprint gate: `color_footprint`

## Not supported
Runtime descriptors and processors (ICC profiles, measured displays); Y'CbCr, Y'PbPr and
narrow-range video signals, chroma siting; HDR transfers (PQ, HLG) and absolute
luminance; color appearance models (CIECAM02, CAM16 beyond its adaptation matrix);
spectral data; alpha as part of a color (formats take it separately) and premultiplied
alpha; SIMD or float-only fast paths; floating-point pixel formats (half floats).

## Ownership, cancellation, allocation
Values only; no allocation, no state. `transform::apply`, `encode_row` and `decode_row`
write only into the caller's spans, and refuse (return false, writing nothing) when the
output is too short.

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
- **`rec709` and `rec2020` decode to scene light.** Their transfers are the camera
  OETFs' inverses, not a display's EOTF; for what a BT.1886 display shows, define an
  RGB space with `gamma_transfer<2.4>`.
- **Out-of-range values pass through conversion.** That is deliberate (no silent
  gamut mapping), but code that stores to an integer format must `clip` or `gamut_map`
  first; `encode` saturates per channel, which shifts hue.
- **Hue at zero chroma is 0, not missing.** Conversions to LCh and Oklch give hue 0
  for an achromatic color; `mix` treats only NaN as a missing hue, so set the hue of an
  achromatic endpoint to NaN to interpolate as CSS does.

## Verification
`tests/color_test.cpp` (`color_test`):
- every space's coordinates for sRGB inputs (primaries, an orange, a dark color, one out
  of gamut) against `tests/reference.py` (mpmath, 60 digits, an independent
  implementation), to 1e-12 or better;
- published values: the IEC 61966-2-1 sRGB matrix and BT.2020 luma at their printed
  precision, Ottosson's XYZ-to-Oklab table, CSS Color 4's lab() for sRGB red, the
  Bradford D65-to-D50 matrix, and Sharma, Wu and Dalal's 34 CIEDE2000 pairs (to their
  four decimals, both orders);
- round trips through every space and through D50 with CAT16, inside and outside the
  gamut, black and white included; white to white under every adaptation method;
- plan lengths (fusion and early meeting) and refused conversions, at compile time;
  conversions in constant evaluation; float results equal to the rounded double result;
- quantization ties to even, saturation and NaN; every 8-bit code and every r5g6b5 word
  decodes and re-encodes to itself; byte order; short buffers refused;
- gamut mapping: results in gamut, lightness within a JND, never further than clipping
  plus a JND, white and black ends, and termination on infinite and NaN chroma;
- CSS hue arcs, wrapped hues and missing hues.

## Performance
`benchmarks/color_bench.cpp` (`color_bench`): written, not yet run (the branch's
machine was busy with another session); numbers to be recorded on an idle machine.
