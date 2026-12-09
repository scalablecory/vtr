# color: a typed, freestanding color library

- Status: active
- Started: 2026-12-09, from e2c047c (the `ntp-math` branch head: `main` was mid-merge of
  `ntp-math`, and this branch uses its `fmath` and the ad-hoc process)
- Worktree: ~/.worktrees/vtr/color

## Request
2026-12-09: "Create an ad-hoc plan and worktree using git-cow. In this session, you will
build a library that fits into this repo, inspired by the research document here:
`~/Documents/Research To Follow Up On/Color Library.md`. The document was created without
fine knowledge of this project's architecture, so treat it as inspiration and
communication of an idea rather than a verbatim work instruction."

The research document proposes retiring a tagged-union "convert to enum value" color
library in favour of: typed color values whose space is a compact compile-time tag;
descriptors that compose primaries, white, transfer and coordinate model; transforms that
are planned, not pairwise; storage and quantization outside the color-space identity;
no implicit conversion, adaptation or gamut mapping; `constexpr` where the math allows,
behind a tested math backend; bulk processing early; runtime descriptors, video, HDR,
rendering and spectral data as later layers.

## Scope
In (0.1.0): the research's "Foundation" and "Colorimetry" layers, as a portable,
header-only, freestanding library `libraries/media/color` (`vtr::color`):
- color values `color<Space, T>` with no per-value metadata;
- static space tags: encoded and linear RGB (sRGB, Display P3, Rec. 2020, Adobe RGB
  (1998)), CIE XYZ, xyY, CIELAB, CIELCh(ab), CIELUV for a named reference white, Oklab
  and Oklch; custom RGB spaces from primaries, white and transfer;
- conversions planned at compile time through each space's canonical connection,
  consecutive matrices fused; a change of reference white refused unless an adaptation
  (Bradford, CAT02, CAT16, von Kries, XYZ scaling) is named;
- color differences: Delta E 1976, 1994, CIEDE2000, Delta E OK;
- explicit lossy operations, separate from conversion: clip, the CSS Color 4 gamut
  mapping, quantization to packed formats (RGB565, RGB888, RGBA8888, BGRX8888 as UEFI GOP
  uses, RGB10A2);
- interpolation with CSS hue-arc policies;
- bulk transforms over spans.
And the math it needs in `fmath`: `pow`, `cbrt`, `sin`, `cos`, `atan2`, `hypot` (generic,
so they go to `fmath`, not `color`).

Out of 0.1.0, listed as later work below: runtime descriptors and processors (ICC-like),
Y'CbCr and video ranges, HDR (PQ, HLG, absolute luminance), appearance models (CAM16),
spectral data, SIMD kernels.

Roadmap overlap: none (`PLAN.md` has no color, display or imaging item). A future
framebuffer console or display driver would use the packed formats (BGRX8888 is UEFI
GOP's common format).

## Work items
- [ ] Decision 0033 (proposed): the `media` area and the color architecture.
- [ ] `fmath`: `pow`, `cbrt`, `sin`, `cos`, `atan2`, `hypot`, tested against glibc.
- [ ] `color` 0.1.0: values, spaces, planned conversion, adaptation, differences,
      lossy operations, formats, interpolation, bulk; tests against published vectors
      (Sharma's CIEDE2000 data, Ottosson's Oklab values, IEC 61966-2-1 matrix) and an
      independent high-precision reference; gates; benchmark; example; footprint.
- [ ] Adversarial review (fresh session).

Later (not started; for the owner to choose):
- Runtime RGB descriptors and a compiled processor (the dynamic path), the meeting point
  with static spaces.
- Y'CbCr / Y'PbPr matrices (BT.601, BT.709, BT.2020 NCL), full and narrow range, chroma
  siting: the "signal" layer.
- HDR: PQ and HLG (BT.2100), absolute luminance context.
- 8-bit decode tables and a float fast path for transfer curves (performance).
- ICC profile parsing (a parser of file input: would need a fuzz target).

## Decisions
- 0033 (proposed): the `media` library area and the color library's architecture.

## Changes to shared rules
- New library area `media` (`cmake/vtr.cmake`, `tools/check-deps`, `tools/check.py`,
  `CLAUDE.md`, `new-library` skill, `libraries/README.md`).
- `fmath` gains functions (it is `ntp-math`'s library; additive only).

## Open questions
- Area name: `media` (color, pixel formats, later images and video signals) or
  `graphics`?

## Log
- 2026-12-09: branch created from `ntp-math` e2c047c. Read the research document; the
  vtr fit: freestanding (no libm, so `fmath` is the math backend the document asks for),
  header-only, no allocation, pay-for-use (a space not named adds nothing).
