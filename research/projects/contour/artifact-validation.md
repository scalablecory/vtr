# Contour artifact validation and behavior changes

Date: 2026-12-12. Owning [investigation](../../../plan/adhoc/smartvektor-patents-artifact-plan.md)
and [API review](../../../plan/adhoc/smartvektor-patents-artifact-api.md).
The measurements characterize the current digital model. They do not establish
ZO hardware fidelity, perceptual transparency or the owner's preferred texture.

## Changes supported by the measurements

Zero-amount dynamics now tracks band, envelope and gain histories by default
while publishing exactly dry samples. The old explicit `bypass_mode::freeze`
remains available with its re-enable consequence. Range-zero/ratio-one structural
identity still freezes unused histories; changing a plan uses a new bank.

`audio-transition` is a separate caller-backed wrapper around two double-output
banks. It preserves excited source/candidate histories, optionally warms the
candidate, crossfades with exact endpoints and commits the active-bank pointer
only after the final output frame succeeds. Cancellation retains the candidate
until a bounded return to source completes. Errors retain typed nested causes;
failed publication does not partially write a multichannel frame. Finite bank
outputs can cancel before the final float32 conversion. A linear fade can dip
when bank phases differ; this is tested behavior, not a transparency guarantee.

`audio-meter` independently reports cumulative per-channel sample peak, DC,
RMS, sample count and over-unity count. Caller-owned compensated double state
is preflighted across all channels before mutation. Counts cannot wrap. The WAV
example's explicit `--meter` reports pre-encoding values and a sample-peak gain
recommendation without applying gain; metered/unmetered output bytes match.
All variable runtime storage is queried and supplied by the caller. Selecting
neither component adds neither component's state or work to the static engine.

## Reproducible experiment

The hosted [tools](../../../tools/audio-artifacts/README.md) export exact float32
inputs/outputs/reference samples, double output intermediates, first-node gain
traces and effective configurations. The 732-case primary matrix covers 10,
11.11125, 44.1, 48, 96 and 192 kHz; low through near-Nyquist bands; Q .1..32;
levels including over-unity; linked/independent channels and one/two stages.
Signals include coherent tones/multitones, impulse, step, sweep, seeded noise,
bursts, ramps, re-enable and long silence. Cases include microsecond control
settings as well as ordinary timing. This targeted matrix is not an exhaustive
Cartesian proof over every real parameter combination.

All 594 periodic configurations also have longer renders: at least 40 times the
slowest actual pole/controller time constant, plus three previous full periods.
Three successive full-period output closures must meet 2e-6 FS, and actual input
cycle mismatch has its own 2e-7 FS ceiling. Half-window gain differences measure
multitone asymmetry; they cannot establish settling. Primary startup records
remain visible rather than being called steady distortion/noise measurements.

Identity, known linear response and clipping calibrations accompany each rate.
The independent linear recurrence reference uses the stored coefficients and
exact quantized input; it does not independently validate coefficient design.
Spectral reports separate resolved harmonics/IMD, folded-bin candidates and
collisions. Neither raw-input subtraction nor a burst's ordinary bandwidth is
labelled processor distortion. No aggregate harmonic count establishes which
products the owner wants to retain.

Acceptance budgets were committed before the bypass change. Version 2 explicitly
corrects settling/peak qualification while retaining the original hard,
numerical and unchanged-output limits. Renderer hashes, complete configuration/
input fingerprints and archived raw-record hashes prevent incomplete or
relabelled matrix acceptance. New resumable renders use an immutable identity,
content-hashed ledger and exclusive child-retained directory lease. Legacy
first-run archives remain unchanged and cannot be resumed by adopting new
provenance. Analyzer/integrity calibrations: 23 passing tests; independent
review findings ART-AN-R1..R5 have reviewed source repairs.

## Measured outcomes

| Measurement | Result and scope |
| --- | --- |
| Valid primary exports | 732; no preparation/processor faults |
| Unchanged processing law | All 714 non-re-enable outputs exactly match baseline bytes |
| Tracking re-enable | All 18 float32 reference errors zero; worst old frozen-history error .028643202 FS |
| First failing old prefix | Case 649: 172801 frames; one fewer frame has zero error. Cases 535/421 similarly reduced and verified against complete histories |
| Supplemental settled renders | 594; all pole/control horizons and three-period closure criteria pass |
| Largest settled absolute DC | 1.13846601e-5 FS, case 214; characterization, not an accepted audibility ceiling |
| Largest retained silence-tail sample | 2.33586206e-6 FS, case 695; a finite observation, not a proof about every future sample |
| Dynamics matrix sample-peak growth | At most 0 dB excluding deliberate linear/clipping calibrations; not a general peak bound |
| Meter numerical criteria | RMS relative error and DC error divided by peak <=2e-12 against long double, including float32 maximum/subnormal values and cancellation |

Case 330 exposed a false peak-convergence plateau: two Fourier time grids
agreed but missed a larger candidate. The checker now bounds grid deficit from
the finite Fourier interpolant's curvature, refines candidates independently
with direct long-double finite-record sinc sums, and compares wider actual
neighboring context on the same interval. Known-sine tests resolve an intersample
peak to 2e-6; production convergence uses abs 1e-4 + rel 1e-4 times peak. These
are finite reconstruction estimates, not certified global maxima/upper bounds or
BS.1770 conformance. Reconstruction checks cover the automatically retained
worst-case subset plus explicitly requested cases; they do not cover every
window in the matrix. Report completion is recorded in the execution ledger
below. Sample-domain metrics cover all primary and supplemental cases.
Both final reports pass: zero declared-budget violations in 732 primary and
594 supplemental cases, with all 24 primary and 12 supplemental retained
reconstruction checks converged. This does not turn characterization metrics
without a perceptual ceiling, such as extreme aliasing, into accepted artifacts.

Retained WAVs include raw audio and explicitly labelled whole-excerpt RMS
matches with common sample-peak scaling. Their scalar gains are recorded. They
are listening aids, not perceptual loudness matching or automatic runtime gain.

## Aliasing and onset limits remain real

Case 108 uses a 4.9 kHz band at 10 kHz, Q=1, independent channels and microsecond
detector/control settings. The maximum native resolved folded-product amplitude
ratio across channels is .0876213419 (about -21.15 dB). The separate reference
study below is channel 0, whose native ratio is .0876129066. An independent
long-double controller holds the
base-rate linear band response fixed and uses analytic coherent interpolation
followed by ideal periodic Fourier lowpass/downsampling. Factor-one disagreement
with the actual processor is only 4.470131e-9 FS. Consecutive doubling references
through 2048x give Richardson-extrapolated convergence 1.67755864e-6 FS against
the predeclared 2e-6 criterion; extrapolated folded ratio is 2.08005821e-8.

The raw 1024x-to-2048x difference remains 4.42602574e-5 FS. Raw rates have not met
the extrapolated criterion, and changing controller integration also changes
the law: the whole .01456-FS native/reference difference is not labelled alias
energy. Nonetheless, strong native folding in this deliberately extreme corner
is established. It is not automatically desired analog character. The current
runtime does not offer antialiasing for arbitrary full-band microsecond
modulation. An optional oversampled/modulation-bandlimited design is a justified
next mechanism, requiring its own API/latency/storage/error budget and converged
reference comparison. That engineering gap stays open; documenting it does not
approve a deferral or establish artifact-free operation over the full surface.

The causal attack study holds a 120 Hz tone at amplitude .25 for two seconds,
then raises it to 1 under an existing 6 dB reduction. At 192 kHz, phase pi/2 and
full punch relief, default 20 ms fast / 5 ms relief-rise timing leaves gain at
-5.9345 dB after 5 ms and -4.1427 dB after 20 ms. Existing 2 ms fast / 1 ms
relief-rise controls improve those values to -.888 and -.318 dB (10 ms: -.0402
dB). The study covers both phases, three rates and punch 0/.75/1. Faster relief
also changes modulation; defaults were not retuned from an onset metric alone.
The WAV keys are `dynamics_fast_ms` and `dynamics_relief_rise_ms`. No causal path
can anticipate the first arriving sample; optional lookahead would require
explicit caller-owned delay, startup/drain and latency contracts.

Headroom remains explicit: float audio can exceed unity, the meter observes it,
and integer encoding keeps its selected clipping policy. No normalization,
denoiser, limiter or invented hiss was added. Neither bounded control gain nor
a crossfade protects arbitrary downstream reconstruction peaks.

## Execution ledger

Generated evidence lives under `build/contour-artifacts/`, outside version
control: `baseline-v2`, `tracking-v1`, `settled-v1`, preserved renderer binaries,
`final-tracking-report`, `final-settled-report`, `alias-v1`,
`minimized-baseline/verified-prefixes.json`, plots and listening WAVs.
The immutable primary manifest registers renderer SHA-256 values; the baseline
is `00a32b2be13d2a0720a382f004170df9b02d52fe9c9037d9730bb0a0aa437bbd`.
Tracking uses `12cba57c71071d45628da4e859f07dff2b17f70063fe436ce98ff3333e11c7e3`;
settled uses `3eab6b938d585bb19ae0fa6aa157e84a632be7a62679f19f3c568a1249a425c1`.
A current schema-2 case-108 rerender reproduces all five settled data files
byte for byte. Raw evidence is local; the small tools/manifests and measured
results are checked in so a new machine can regenerate it.

Current checks: the six affected library gates pass (GCC, optimized Clang,
ASan/UBSan, all four portable link profiles, lint, dependencies, standalone and
release checks). The selected 79 native tests also pass in the FMA-capable ISA
profile (normal contraction-off policy) and sanitizer profile; WAV CLI checks
pass under sanitizers. Separately, 92 cases pass explicit Clang contraction-enabled
probes with `-march=x86-64-v3 -ffp-contract=fast`, including gain curves, dynamics,
both publishers, transitions, meter, Contour, WAV observers and allocation checks.
The probes use `tools/probe.py`, the two test-runner source files and the model
test's usual allocation-wrap linker flags. The first probe setup omitted the
runner implementation and produced link failures; the corrected complete run
is `build/artifact-fma-contraction-final.log`, with zero failed cases. Updated
smoke executes on all four freestanding QEMU profiles. Two 60-second no-merge campaigns are clean:
5,231,679 configuration-parser and 5,676,209 WAV-parser executions. No thread
mechanism was added. GCC/optimized Clang also pass the selected runtime,
calibration, CLI and corpus replay suites. All 19 deliberate runtime/analyzer
mutations are killed; source restoration is byte-for-byte. The reproducible
specification is `tools/audio-artifacts/mutations.json`, covering tracking,
double publication/mixing, recursive conflicts, no-op lifetime, fade weights/
commit/cancel/overflow, meter state/count guards, observer failure, matrix
fingerprints, budgets, reference ratios, schema completeness and peak grid bounds.
Final restored GCC confirmation is recorded in the owning plan.

Quiet timing is blocked, not passed: `tools/perf/lock.py run --wait 0 -- ...`
refused first at load 13.23 (limit 1.00), with no builder running; the final
retry also refused at load 9.96 with other CMake/Ninja builders. The new-library skill
requires "Take numbers only on a quiet machine". No CPU/throughput comparison
was taken. This does not block the sample-based measurements above. The open
antialias-control gap and the owner's untested sound preference remain separate
from that timing blocker; no overall production-ready claim follows.
