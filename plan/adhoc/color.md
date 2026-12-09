# color: a typed, freestanding color library

- Status: merged (c088888, 2026-12-09, at the owner's request); open: benchmark numbers
- Started: 2026-12-09, from e2c047c (the `ntp-math` branch head: `main` was mid-merge of
  `ntp-math`, and this branch uses its `fmath` and the ad-hoc process); rebased onto
  `main` 4676e14 on 2026-12-09, after `ntp-math` landed
- Worktree: ~/.worktrees/vtr/color (removed with its branch, 2026-12-09)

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
- [x] Decision 0033 (accepted by the owner, 2026-12-09): the `media` area and the color architecture.
- [ ] `fmath`: `pow`, `cbrt`, `hypot`, `sin`, `cos`, `atan`, `atan2`. Partial:
      implemented, within 1 ulp (pow: 2 + |y ln x|/16) of glibc's long double functions
      (`fmath_test`), 2/pi table recomputed from Machin's formula, gates pass; benchmarks
      written, not run (owner, 2026-12-09: another session is using the machine);
      reviewed 2026-12-09, its findings (R-C1, R-C2, R-PF1) fixed. Remaining gap:
      benchmark numbers.
- [ ] `color` 0.1.0: values, spaces, planned conversion, adaptation, differences,
      lossy operations, formats, interpolation, bulk. Partial: implemented and tested
      (`color_test`: mpmath reference `tests/reference.py`, IEC 61966-2-1, BT.2020 luma,
      Ottosson's table, CSS Color 4, Sharma's 34 CIEDE2000 pairs, round trips, plan
      lengths, exhaustive 8-bit and r5g6b5 codes, gamut-mapping properties), example and
      footprint gate, `tools/check.py gate color` passes; benchmark written, not run
      (its `color_bench_smoke` ctest entry ran once inside the gate, a functional check,
      no numbers taken); reviewed 2026-12-09, its findings fixed (below). Remaining gap:
      benchmark numbers.
- [ ] Benchmarks (`fmath_bench`, `color_bench`) run on an idle machine, numbers into the
      READMEs.
- [x] Adversarial review (fresh sub-agent, 2026-12-09): findings below, each fix to land
      with a test. The reviewer read every header in full and sampled `color_test.cpp`;
      `tests/reference.py` and `color_bench.cpp` were not read.

Review findings (2026-12-09), all fixed or documented. Regression tests: `fmath_test`
(worst sin/cos arguments, pow overflow boundary) and one `color_test` case per finding
("R-..." in its name). The reviewer's repros (scratch) rerun clean against the fixes;
the new tests use names the fixes introduced, so they were not run against the old code.
- [x] R-C1 (fixed: exp(z - ln 2) doubled above z = 709; `pow(x, 1)` is x) `fmath::pow` gives NaN, not +inf, just past overflow (pow(2, 1024.0098)):
      exp(z.hi) is inf and z.lo < 0 makes inf - inf. Test: pow overflow boundary.
- [x] R-C2 (fixed: pi/2 in four parts, 152 bits; worst 0.47 ulp over all k < 667000,
      the worst arguments in `fmath_test`) `fmath::sin`/`cos` up to 3.35 ulp in the Cody-Waite range (|x| < 2^19 pi/2):
      119 bits of pi/2 are not enough near multiples of pi/2 (e.g.
      sin(0x1.39c6fd67805a7p+19)). README and header claim 1 ulp. Test: the worst
      arguments for k < 667000.
- [x] R-C3 (fixed: in-gamut check first; lightness compared with the destination's own
      white, `rgb_max<Dst>`) `gamut_map` returns {1,1,1} for Oklch L >= 1 before checking the gamut: an
      in-gamut 244 cd/m^2 grey maps to PQ peak (10000 cd/m^2); any HDR value in
      `rec2100_linear` collapses to 203 cd/m^2.
- [x] R-C4 (fixed: exact `detail::wrap_degrees`) `mix` hue wrapping casts h/360 to long long: UB and a hue outside [0, 360)
      for |h| > 3.3e21.
- [x] R-C5 (fixed: continued along the tangent at the peak, both ways; documented as an
      extension) `pq_eotf` of signals >= ~1.99 is NaN (denominator c2 - c3 p crosses 0);
      out-of-range values are documented as passing through.
- [x] R-C6 (fixed: Y kept, chromaticity the white's; X, Z not representable,
      documented) xyY of X+Y+Z = 0 with Y != 0 (imaginary colors) drops Y.
- [x] R-P1 (fixed: overlapping spans refused, `std::less` order) `transform::apply`: partially overlapping spans give wrong results, and the
      "same memory" claim is a strict-aliasing violation; make the contract no overlap.
- [x] R-P2 (fixed: NaN gamma and colors) `hlg_system_gamma` / `hlg_ootf` with peak <= 0: no guard.
- [x] R-P3 (fixed: 0 to 32 bits defined, wider clamps) public `quantize_unorm(v, bits)` with bits = 32 shifts by the width (UB).
- [x] R-H1 (fixed: `rgb_max<S>`, from the transfer or `linear_max`; unorm formats take
      `unit_rgb_space` only) `in_gamut`/`clip`/`encode` assume every RGB space is the unit cube; wrong for
      `rec2100_linear` and scene-linear `acescg` (highlights cut at reference white).
- [x] R-H2 (addressed: display-referred `rec709_display`, `rec2020_display` and their
      Y'CbCr, BT.1886; the README directs video display there) rec709/ycbcr_bt709 -> srgb is scene-referred with no OOTF (documented; the
      default video-to-display path).
- [x] R-H3 (documented in the README) a custom white equal to D65's xy still needs a named adaptation (nominal type
      identity): document.
- [x] R-H4 (documented: README hazard and gamut.hpp) `gamut_map` needs source and destination under D65: document or lift.
- [x] R-PF1 (fixed: constexpr tables; g++-14 -O2 divisions 20 -> 10, none per term;
      timing still to measure) fmath series coefficients are divided out at run time (atan tail, sin/cos
      kernels, log_dd): make them constexpr tables. Measure when benchmarks run.
- [x] R-D (fixed, each one) docs: fmath README accuracy claims (C1, C2); gamut.hpp comment (C3); decision
      0033 names `adapt<>` and `quantize` (not the API), lists video and HDR as not
      covered, omits `atan`; color README overstates round-trip and custom-space
      coverage; top-level README.md lists areas without `time` and `media`.
- [ ] Signal layer: Y'CbCr / Y'PbPr matrices (BT.601, BT.709, BT.2020 NCL), full and
      narrow range quantization. Partial: implemented (`signal.hpp`) and tested against
      the reference and the published colour bars (BT.601, SMPTE RP 219 at 8 and 10
      bits, JFIF), code round trips exhaustive at 8 and 10 bits, `tools/check.py gate
      color` passes; benchmarks written, not run (the gate's smoke run only); reviewed
      2026-12-09 (no findings of its own; R-H2's display spaces added). Remaining gap:
      benchmark numbers. Chroma subsampling and siting out of scope (4:4:4).
- [ ] HDR: PQ and HLG (BT.2100), absolute luminance context. Partial: implemented
      (`hdr.hpp`: PQ in cd/m^2 and as a relative transfer with 203 cd/m^2 at 1, HLG
      OETF, the HLG OOTF and its inverse) and tested against the reference and BT.2408's
      anchors, `tools/check.py gate color` passes; benchmarks written, not run;
      reviewed 2026-12-09, its findings (R-C3, R-C5, R-P2, R-H1) fixed. Remaining gap:
      benchmark numbers. Tone mapping (BT.2390 EETF) not in scope.

Later (in this order):
- Runtime RGB descriptors and a compiled processor (the dynamic path), the meeting point
  with static spaces.
- 8-bit decode tables and a float fast path for transfer curves (performance).
- ICC profile parsing (a parser of file input: would need a fuzz target).

## Decisions
- 0033 (accepted): the `media` library area and the color library's architecture.

## Changes to shared rules
- New library area `media` (`cmake/vtr.cmake`, `tools/check-deps`, `tools/check.py`,
  `CLAUDE.md`, `new-library` skill, `libraries/README.md`).
- `fmath` gains functions (it is `ntp-math`'s library; additive only).

## Open questions
None: the owner delegated them (2026-12-09: "You make the decisions this session").
Decided:
- Area name `media`, not `graphics`: it holds color, pixel formats and later image and
  video signals; `graphics` suggests rendering, which no library here does.
- Next item: the video signal layer (Y'CbCr for BT.601, BT.709 and BT.2020 NCL, full and
  narrow range), then HDR (BT.2100 PQ and HLG). Both are fixed by published standards and
  testable against them. The float fast path waits for benchmark numbers (the machine is
  busy); runtime descriptors and ICC parsing come after.

## Log
- 2026-12-09: branch created from `ntp-math` e2c047c. Read the research document; the
  vtr fit: freestanding (no libm, so `fmath` is the math backend the document asks for),
  header-only, no allocation, pay-for-use (a space not named adds nothing).
- 2026-12-09: `fmath` gained pow, cbrt, hypot, sin, cos, atan, atan2. Found on the way:
  glibc's double `cos` is 8 ulp off at 0x1.6ac5b262ca1ffp+849 and its `cbrt` is not
  always within 1 ulp (mpmath agrees with fmath), so the tests use glibc's long double
  functions as the reference.
- 2026-12-09: `color` 0.1.0 written (six headers). Departures from the research
  document, for vtr: no runtime descriptor path yet (later item); the "transform
  properties" are reduced to what the types already enforce (no implicit white change,
  lossy operations separately named); computation in double through `fmath` rather than
  a pluggable numeric backend. Oklab is defined from linear sRGB (Ottosson's M1), so its
  white is exact and other spaces reach it by one fused matrix. BT.709's printed
  constants leave a step at beta; kept as printed and documented (README, hazards).
- 2026-12-09: the owner asked that benchmarks be written but not run in this session
  (another agent session is using the machine).
- 2026-12-09: the owner delegated the open questions ("You make the decisions this
  session"): area `media`; next the signal layer, then HDR.
- 2026-12-09: signal layer. `ycbcr<Rgb, K>` is a space over the encoded R'G'B' with one
  matrix, so the planner fuses it (two coefficient sets over one R'G'B' convert by one
  matrix). Found: BT.601's 0.299/0.114 derive from the 1953 NTSC primaries and
  illuminant C, not from the SMPTE C or EBU primaries its signals use (Kr 0.212 there);
  documented as a hazard, the printed values kept. Every published colour bar matched on
  the first run.
- 2026-12-09: HDR. The library's spaces are relative, so each HDR space states what 1
  means: PQ's display light puts BT.2408's 203 cd/m^2 at 1 (CSS Color HDR's choice, so
  sRGB white lands on HDR reference white); HLG is scene light, with the OOTF a separate
  explicit call taking the display peak. Decided against making HLG unconvertible
  without the OOTF: scene-referred conversion is what rec709 already does, and the
  README names the hazard.
- 2026-12-09: adversarial review by a fresh sub-agent; every finding fixed or documented
  (Review findings above). Merged into `main` as c088888 at the owner's request, after
  `main` reached M2 (e2f5dbe); the merge was clean and both gates pass on it. Open:
  benchmark numbers on an idle machine.
- 2026-12-09: the owner accepted decision 0033.
- 2026-12-09: the open items (benchmark numbers) were carried into phase 8 by the
  2026-12-09 review (`plan/reviews/2026-12-09-s4-s6.md`, P-3); they are tracked there.
