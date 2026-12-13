# Contour artifact analyzers: independent draft review

Index: ids none. Subject: The Contour artifact analyzers (draft).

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

## ART-AN-R5 — High: resumed settled renders can be relabeled with a different renderer

**Locations:** `tools/audio-artifacts/render_settled.py:16` through `:28`,
`:38` through `:48` (follow-up draft).

`complete()` validates flags and file lengths, but not renderer identity, the
expected case/configuration, or content hashes. `main()` first overwrites
`render-provenance.json` with the currently supplied renderer hash, then silently
reuses every old complete case. Resuming a directory produced by renderer A using
renderer B therefore labels A's old results with B's identity. The same problem
occurs after a case-table change. The source matrix is checked only by two counts,
not by its reviewed manifest. This breaks the evidence chain even if all reused
files have plausible sizes.

**Required resolution/repro:** keep existing provenance immutable, compare the
renderer and source/case-manifest identities before reuse or any overwrite, and
bind each reusable case's configuration/content hashes to that provenance. Require
the expected case ID, channels and frame/analysis geometry rather than trusting
whatever metadata is present. Reject incomplete/conflicting existing results
explicitly. Render a small accepted fixture with renderer A, then resume with a
different renderer or source configuration: it must reject while leaving original
provenance/data intact. Change a byte without changing length and verify integrity
checks catch it. Test a same-renderer valid resume separately.

## Follow-up source disposition after analyzer repairs

- **R1 matrix coverage:** exact ID, calibration-count and input/config fingerprint
  checking now prevents the original vacuous subset acceptance. However the
  fingerprint field list omits newly exported `bypass`, `control_seconds`,
  `onset_db`, `onset_width_db` and `floor_db`. Those alter processing while leaving
  the advertised configuration fingerprint unchanged. Preserve an explicit
  legacy-baseline interpretation if old records lack these fields; version and
  bind all current controls/settling semantics rather than silently omitting them.
  R5 separately tracks resumption/provenance integrity.
- **R2 budget wiring:** analyzer thresholds now come from versioned JSON; native
  C++ criteria are explicitly listed and mismatched edits rejected. Version 2
  documents the legitimate replacement of half-window modulation/asymmetry with
  full-period closure and a declared settling horizon, preserving v1 numerical
  limits. This addresses the reported missing wiring in the reviewed paths.
- **R3 extrapolation:** each extrapolated pair now calls a factor-ratio check;
  skipped intermediate factors fail instead of constructing an invalid doubling
  cancellation. Source and the new synthetic tests address the named defect.
- **R4 peak estimate:** narrow/wide actual context uses the same measurement
  interval, Fourier grid candidates are cross-checked by direct long-double sinc
  summation/refinement, and method/context differences use versioned budgets.
  Search coverage is explicitly qualified as finite/candidate-based, with no
  certified maximum/upper-bound claim. This addresses the original mismatch of
  methods/intervals. Final real-fixture convergence evidence was still active at
  this intermediate source-review checkpoint; see the completed evidence below.

Reviewed `pole_seconds()` in the native exporter: it uses the actual section's
denominator roots and dominant magnitude, converts radius to `-1/(Fs*log(r))`,
handles zero/unstable radius, and includes selected band/Contour section poles
plus all controller time constants. Settled prehistory rounds up the declared
40-time-constant horizon and adds three complete periods; the analyzer checks
the actual preceding-period horizon and all three input/output cycle differences.
No concrete arithmetic or off-by-one defect was found in this formula for the
fixed generated matrix. This is a conservative qualification combined with
observed local closure, not a proof about every possible processor parameter.

Read the revised analyzer/runner/native code and the new validation, resumption
worker and synthetic test files without running them. Author-reported calibration
passes and completed rerenders were not independently rerun here. Runtime source
and analyzer files remain untouched by this reviewer; only review reports changed.

## Final source pass: R1/R5 integrity repairs

Read the full new `render_integrity.py`, worker integration, all six integrity
tests, updated configuration validation/tests, both complete primary profiles and
supplemental manifest fields, runner integration and revised peak grid criterion.
No jobs were run and no implementation files changed during this pass.

**R1:** the official v2 manifest now fingerprints every recorded effective
control, including bypass, in distinct freeze/track profiles. Schema-1 archives
require a registered preserved renderer identity, explicit fixed-control
interpretation and the complete raw-record fingerprint; mixed/relabelled archive
content is rejected. Schema-2 analyzer records must declare the controls.
Acceptance requires the preserved renderer argument. These source repairs address
R1's named matrix/configuration/legacy-provenance defects. The original archives
retain their effective policy rather than being relabelled to match a new default.

**R5:** immutable schema-2 directory identity is checked before reuse; a new
directory must be empty, and legacy/foreign directories are refused. Per-case
ledger entries bind configuration plus JSON and all five data-file hashes;
completion publishes the ledger atomically. The exclusive directory lease is
passed to native children and released by closing the open description, so a
surviving child retains ownership after its parent's descriptor closes. Owned
uncommitted filenames alone may be reclaimed. These address the original
different-renderer relabelling and same-length content reuse repros.

One remaining completion-boundary strictness issue was reported to the author:
`render_integrity.request_config()` unconditionally supplies legacy defaults,
including when `describe_record()` examines schema-2 rendered metadata. A missing
`control_seconds` field is therefore accepted as complete when its default matches
the request, although later analyzer normalization rejects it. Require every
schema-2 effective control at this completion boundary too, and prove omission
fails before a ledger entry is published. Explicit legacy-source normalization
can remain separate. This is a remaining R5 validation case, not a new finding ID.

**R4:** the revised Fourier estimate now bounds the finite Fourier interpolant's
time-grid deficit using the sum of harmonic amplitudes times squared angular
frequency and `1/(8*factor^2)`. Thus equal adjacent coarse-grid maxima alone
cannot trigger convergence; method/context checks and finite/candidate-based
qualifications remain. No concrete algebraic defect was found in that added
criterion. Author-reported case-330 convergence was not independently rerun.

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

Final omission check: `request_config()` now routes schema-2 records through
`normalize_config()` before describing or ledgering completion. The new test
deletes each fixed effective control and bypass in turn and requires rejection.
Inspected `build/artifact-calibration-final.log`: all 23 analyzer/validation/
integrity tests pass, including that omission case. These are retained author
results, not reviewer reruns. **R1 through R5 have reviewed source repairs for
their named defects; no concrete residual defect was found in this final pass.**

At that intermediate source-review checkpoint, the artifact acceptance boundary
remained **partial: final full-report measurement, convergence evidence, gates and
mutations still active**. The final evidence section below supersedes that status.
Repairing
the verification tools does not itself establish the processor's artifact quality
or turn finite reference estimates into universal bounds.

## Final evidence and claims disposition

Read `research/projects/contour/artifact-validation.md` in full and inspected both
completed report summaries, full per-case metric summaries, retained peak detail
counts, alias reference summary and verified failing-prefix records. The final
primary report has 732 complete cases, zero preparation/processor faults and zero
declared-budget violations; all 714 non-re-enable output hashes match the baseline
and all 18 re-enable reference errors are zero. All 594 supplemental cases are
classified `settled_periodic` under the pole/control horizon and repeated-cycle
criteria, with zero declared-budget violations. Retained reconstruction checks
converge for 24 primary and 12 supplemental cases. They remain selected finite
reference checks, not reconstruction bounds for every matrix window.

Inspected author-produced runtime/analyzer mutation logs: all 14 runtime and five
analyzer mutations are killed. Inspected the restored GCC confirmation: 89 native
cases, analyzer calibration, CLI and both corpus replays pass. The retained final
Python calibration log establishes 23 calibration/validation/integrity cases.
Six affected gate logs end in all-steps-passed; the selected FMA-capable ISA
profile (contraction off) and sanitizer logs show 79 native cases pass, with the
WAV CLI also passing under sanitizers. Separately inspected
`build/artifact-fma-contraction-final.log`: the corrected explicit
contraction-enabled probe run completes with 92 native cases and zero failures.
This is retained author-produced evidence, not an independent reviewer rerun;
the earlier linker-setup failures are not counted as test failures or passes. The
two recorded 60-second parser campaigns are clean. These were evidence reads,
not independent reruns or performance measurements by this reviewer.

The moved exporter schema/control metadata now precedes the preparation-failure
return, so preparation-rejected records retain the same declared metadata/control
boundary. No implementation defect was found in that small final change.

The research report appropriately separates measured criteria from perceptual
approval and full-surface guarantees. One scope clarification was sent to the
author: case 108's `.0876213419` native folded-family ratio is the maximum over
independent channels, while the high-rate reference and factor-one calibration
are channel 0 (factor-one ratio `.0876129066`). Label these scopes explicitly or
quote the channel-0 native value for the direct comparison. This does not change
the established extreme-corner engineering concern.

The author subsequently corrected the research report to label the native
channel maximum and quote channel 0 separately, resolving that wording concern.

**Final review disposition:** the named runtime/API/analyzer defects have repaired
source and their retained acceptance evidence. The declared numerical, lifecycle,
matrix and selected reconstruction criteria now have completed evidence in this
session. No new concrete implementation defect was found in the final claims
pass. This is **not overall production-ready approval**: strong native folding at
the full-band microsecond-control corner remains an open engineering gap;
extrapolated high-rate convergence does not classify the entire native/reference
difference as alias energy, and raw-rate convergence remains separately reported.
The owner's desired audible texture remains untested. Quiet timing was explicitly
refused at load 13.23 versus limit 1.00; no CPU/throughput result is accepted.
The final retry also refused at load 9.96 with other CMake/Ninja builders; it
does not change that blocked timing disposition.
Passing the declared artifact budgets does not approve a deferral of those gaps,
certify inaudibility or establish artifact-free behavior over the full accepted
parameter surface.
The separate runtime review tracks source/runtime defects. Declared matrix,
calibration, selected reference convergence, gate and mutation evidence is
complete as recorded above. Broader artifact-free acceptance over the full
parameter surface remains unresolved because of the measured aliasing gap;
perceptual preference and quiet timing also remain open. Functional test results
alone establish none of those broader claims.
