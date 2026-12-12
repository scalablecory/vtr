# Contour artifact analyzers: independent draft review

- Date: 2026-12-12
- Runtime baseline: `2bf5e3e7`; offline tool drafts read afterward
- Owning plan: [smartvektor-patents](../adhoc/smartvektor-patents.md)
- Method: fresh-session adversarial source review; no builds, tool runs, mutations
  or source edits while author gate readers were active

These findings concern the verification tools and their completion claims. They
are source-traced **plausible pending executable repro**, not newly measured
failures. Commit this report before tool fixes, and retain failing-first analyzer
tests for the behavior corrected. Folded-family metrics remain alias candidates;
finite reconstruction estimates remain estimates, never certified upper bounds.

## ART-AN-R1 — High: acceptance can succeed on an incomplete matrix without calibration cases

**Locations:** `tools/audio-artifacts/run.py:149` through `:152`, `:180` through
`:185`, `:210`.

The runner accepts any nonempty set of `case-*.json`. Identity and linear
calibration use `any()` over whatever matching cases happen to be present, so both
checks pass vacuously if all calibration cases are absent. There is no expected
case-ID/configuration manifest for the promised 732-case matrix. A directory
containing one successful ordinary band case can therefore pass `--check`, even
when an interrupted render omitted every difficult case and all calibrations.

**Required resolution/repro:** distinguish explicit subset/exploratory analysis
from matrix acceptance. Acceptance must verify the exact declared IDs, required
calibration families, full exports and matching case/configuration identities.
Delete a calibration case and an ordinary stress case from an otherwise complete
fixture; each acceptance run must fail rather than silently shrink its domain.
A subset report must label its coverage and cannot claim full-matrix acceptance.

The provenance boundary should accompany that manifest: native reference files
currently contain only doubles, and `--renderer` is optional even for acceptance.
Record a durable association between raw exports, the preserved renderer/reference
binary identities, case-table version and actual case/configuration. Analysis-time
Python hashes and git HEAD alone do not establish what produced old raw files.

## ART-AN-R2 — Medium: versioned budgets are not consistently executable criteria

**Locations:** `tools/audio-artifacts/run.py:120`, `:163` through `:185`;
`tools/audio-artifacts/budgets-v1.json`.

The JSON contains `steady_gain_half_mean_drift_db_max`, but the measured
`gain_half_mean_drift_db` is never compared with it. Peak convergence calls use
function defaults instead of the versioned absolute/relative fields. Linear
calibration compares against literal `2e-6`, rather than its budget field.
Changing those JSON criteria does not change the corresponding acceptance
behavior. Other hard criteria may intentionally belong to runtime unit tests,
but the runner does not state a per-criterion evidence ownership map.

**Required resolution/repro:** consume every analyzer-owned threshold from the
versioned table, and explicitly map runtime-owned criteria to their test/evidence
gate. If drift is only a diagnostic/nonsteady-window classifier, represent it as
such instead of an unenforced maximum. Tighten each analyzer threshold around a
known fixture and prove `--check` changes result. Do not silently label an unmet
settling condition transparent; classify the window and retain the failed
assumption separately.

## ART-AN-R3 — Medium: Richardson extrapolation silently assumes missing factors exist

**Locations:** `tools/audio-artifacts/analyze_alias.py:31` through `:51`, `:56`.

Reference files are optional/skipped, but every available factor >=16 uses
`2*current - previous`. That cancellation is valid for the claimed first-order
doubling sequence only when the previous factor is exactly half the current one.
For files at factors 1, 16, 64 and 256 it constructs unrelated extrapolations and
may still declare convergence from a small final difference. Even a first pair
1→16 is incorrectly extrapolated. The code does not retain the previous factor
or verify the ratio before applying the model.

**Required resolution/repro:** require complete doubling pairs/sequences for the
reported extrapolation convergence, or use a ratio-aware formula with explicit
method/order assumptions and sufficient successive pairs. Delete an intermediate
factor and require an explicit missing-evidence error or clearly nonconverged
report. A synthetic reference with known first-order error should converge under
the correct sequence and expose an incorrect ratio. Factor-one law/response
calibration remains independently mandatory.

## ART-AN-R4 — Medium: interior peak acceptance does not compare independent methods or context lengths

**Locations:** `tools/audio-artifacts/analysis.py:94` through `:111`;
`tools/audio-artifacts/run.py:107` through `:122`, `:177` through `:179`.

The accepted `interior_peak_reference.converged` flag compares only Fourier
padding/time-grid deltas. Windowed-sinc values are calculated on a separately cut
WAV excerpt with different zero-extension boundaries, so they cannot establish
independent agreement over the same contextual interval. The fixed 512 neighboring
samples are not varied; Fourier padding convergence establishes the approximation
to that fixed zero-extended excerpt, not convergence with respect to omitted real
stream context. This is narrower than a two-method, context-checked peak result.

**Required resolution/repro:** evaluate sinc and Fourier methods over the same
interior interval and actual neighboring samples, vary interpolation/kernel length
and available real context separately, and report method/context/grid differences
against versioned budgets. Preserve the finite-estimate qualification. Calibrate
an excerpt where a cut creates a spurious peak and a near-Nyquist or long-context
signal where the methods/context lengths disagree; acceptance must not claim
convergence merely because Fourier self-deltas are small.

## Additional limits observed

The high-rate native reference analytically reconstructs ideal source tones using
the fixed base-rate band response; its nonlinear band input is not obtained from
the stored float32 input. Factor-one calibration measures the combined numerical,
source-quantization and warmup mismatch. Preserve that error floor in the report
and require it to remain small relative to any attributed high-rate difference;
do not describe this as an exact quantized-input nonlinear reference. Holding the
base-rate response fixed is a useful separation from coefficient redesign.

The first-failure prefix verifier retains full causal prehistory and compares
input/output/reference bytes to the original prefix before checking the boundary.
This is meaningful causal prefix reduction, not parameter minimization. It checks
the three ranked retained events, which should remain explicitly stated coverage.

The harmonic analyzer is calibrated against coherent amplitude/DC, selected
product/folded families, collision detection and deliberate clipping; noncoherent
window normalization also has a separate test. It does not separate every alias
from all intentional products, and no such approval is given by this review.

## Read scope and disposition

Read all current source in `tools/audio-artifacts`: `analysis.py`,
`analyze_alias.py`, `run.py`, `reduce_events.py`, `test_analysis.py`, `export.cpp`,
`alias_reference.cpp`, `cases.hpp`, the budget JSON, README and pinned dependency
list. No measurements or performance claims were independently rerun here.

The runner/analyzer acceptance boundary remains **partial: ART-AN-R1 through R4**.
The separate runtime review tracks source/runtime defects. Artifact quality,
budget completeness, calibrated reference convergence, matrix coverage and final
gates remain active work; runtime functional tests do not close them.
