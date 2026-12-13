# 0033: The color library and the `media` area

- Status: accepted (by the owner, 2026-12-09; decided on the branch under the owner's
  delegation, "You make the decisions this session")
- Date: 2026-12-09
- Phase: none; ad-hoc branch `color` (`plan/adhoc/color.md`). No roadmap item overlaps.
- Governs: `libraries/core/fmath/`, `libraries/media/color/`, `tools/check.py`

## Context
The owner asked for a color library in the spirit of an outside research document
(`~/Documents/Research To Follow Up On/Color Library.md`, 2026). Its argument: a flat
enum of color types with pairwise conversions does not scale and hides policy. Color
values should carry their meaning in a compact type; what a space means (primaries,
white, transfer, coordinate model) is a descriptor; conversion is planned through
canonical connections, not a pairwise table; storage and quantization are not part of a
space's identity; lossy operations (gamut mapping, clipping, quantizing, chromatic
adaptation) are never implicit.

vtr adds constraints the document did not know about: freestanding targets with no libm,
no heap and no exceptions; strict pay-for-use; C++23 with libstdc++ 14, where
`<cmath>` is not usable in constant evaluation or in freestanding builds.

The library fits none of the five areas (`core`, `io`, `net`, `platform`, `time`).

## Alternatives
Representation of a color value:
- **A. Runtime tagged value** (space enum plus coordinates, as the old library). One
  type, dynamic dispatch on every conversion, a tag byte per value, every conversion
  linked in whether used or not. Fails pay-for-use.
- **B. Every facet a template parameter** (`color<rgb, rec2020_primaries, d65, pq, ...>`).
  Precise, but long types, long diagnostics, and an intimidating API for plain sRGB.
- **C. One space tag plus the number type (chosen).** `color<srgb, float>`; the tag is
  a type whose static members describe the composition. Custom spaces are new tags built
  from the same descriptor pieces.

Conversion:
- **Pairwise functions** (GIL style): N^2 code, gaps where a pair was not written.
- **Runtime graph search**: needs runtime descriptors and dispatch.
- **Canonical connection, planned at compile time (chosen).** Each space names a parent
  and one step to it; roots are CIE XYZ for a named white. `convert<Dst>(c)` walks both
  spaces to their common ancestor and composes the steps, fusing consecutive linear steps
  into one matrix at compile time.

Math backend:
- **`<cmath>`**: not freestanding (needs libm), not constexpr in C++23.
- **Builtins** (`__builtin_pow`): call libm at run time.
- **`fmath` (chosen)**: the project's freestanding, constexpr, double-precision functions,
  extended with `pow`, `cbrt`, `sin`, `cos`, `atan`, `atan2` and `hypot`. One
  implementation at
  compile time and at run time, so a constant and a computed value agree.

## Decision
- New area `libraries/media/` (color, with its pixel formats, video signals and HDR now;
  images later).
- `libraries/media/color` (`vtr::color`, `<vtr/color/...>`, namespace `vtr::color`),
  header-only, portable, depending only on `fmath`.
- `color<Space, T>`: three coordinates of type `T` (`float` or `double`), nothing else;
  `sizeof(color<srgb, float>) == 12`. Alpha is not color: packed formats take it
  separately.
- Space tags: `rgb<Def>` and `rgb_linear<Def>` from an `rgb_definition` (primaries,
  white, transfer); `xyz<W>`, `xyy<W>`, `lab<W>`, `lch<W>`, `luv<W>` for a white tag `W`;
  `oklab`, `oklch`. Named aliases: `srgb`, `srgb_linear`, `display_p3`, `rec2020`,
  `adobe_rgb`, and their linear forms.
- RGB-to-XYZ matrices are derived from the primaries and white chromaticities in double
  at compile time (as CSS Color 4 does), not taken from published rounded tables; tests
  compare against the published ones at their printed precision.
- Conversion never changes the reference white. A path whose roots differ does not
  compile; `convert<Dst>(c, method)` (Bradford, CAT02, CAT16, von Kries, XYZ scaling)
  names the adaptation, and a transform object can include it.
- Conversion preserves out-of-range values. `clip`, `gamut_map` (CSS Color 4, Oklch
  chroma reduction) and quantization (`quantize_unorm` and `encode` for pixel formats,
  `quantize_signal` for video codes) are separate, named, lossy operations. Each RGB
  space has a nominal range (`rgb_max`): the unit cube for signals, wider for HDR linear
  light, unbounded for scene-linear spaces.
- Computation is in double; a `float` color is rounded once at the end of a transform.

## Consequences
- Easier: a composition names only the spaces it uses and pays for nothing else; new
  RGB spaces are four constants; conversions between any two connected spaces exist
  without being written.
- Harder: double arithmetic through `fmath` costs more per pixel than a float `powf`
  (measured in the benchmark); targets without a double FPU pay soft-float. A float path
  and 8-bit decode tables are later work.
- Covered after the first cut, on the same branch: video signals (Y'CbCr, integer codes,
  BT.1886 display decoding) and BT.2100 HDR (PQ, HLG and its OOTF), as spaces and
  explicit functions within this design.
- Not covered: runtime descriptors (ICC profiles, measured displays), tone mapping,
  appearance and spectral models. The static tags are designed to have runtime
  equivalents later without changing their meaning.
- Revisit if a consumer needs per-pixel throughput the double path cannot give, or a
  space whose connection is not a tree (a space with two parents).

## Evidence
- `<cmath>` constexpr scope in C++23: P0533R9 (only the simple functions).
- CSS Color 4 (W3C CR, 2024) sample conversion code derives matrices from chromaticities;
  CIEDE2000 test data: G. Sharma, W. Wu, E. Dalal, "The CIEDE2000 color-difference
  formula", Color Res. Appl. 30(1), 2005 (34 pairs, fetched 2026-12-09).
