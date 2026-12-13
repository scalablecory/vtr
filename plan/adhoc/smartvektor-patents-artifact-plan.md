# Contour artifact investigation and behavior limits

- Document type: proposed investigation plan
- Date: 2026-12-12
- Author: Codex
- Owning plan: [smartvektor-patents](smartvektor-patents.md)
- Baseline: `0dd14e52`
- Scope: the owner prioritizes artifact testing and revisiting behavior limits;
  a release contract is not a priority. Execution is authorized on 2026-12-12:
  "okay, execute your plan now." Candidate mechanisms remain evidence-driven.
  Current API/acceptance review: [artifact API](smartvektor-patents-artifact-api.md).

## 1. Establish a reusable, independently checked measurement harness

Promote the retained stationary and amount-fade probes into a deterministic
offline harness. Measure the actual processor, with the exact float32-quantized
input also supplied to independent references. Separate input quantization,
intended static EQ, intended control action, output rounding and newly generated
products. Subtracting the raw input is not a distortion measurement for an EQ.

Calibrate the analyzer with identity, known linear responses and deliberately
distorted cases. Use coherent-tone measurements where appropriate and explicitly
normalized/windowed analysis elsewhere; a burst's ordinary bandwidth is not
automatically processor distortion. Keep reference error/convergence visible.
Higher precision checks rounding, but does not by itself identify aliasing.
Higher-rate alias references must converge and match the intended linear
response, delay and level before differences are attributed to aliasing.

Record harmonics, intermodulation/sidebands, folded products, DC, gain ripple,
ringing/decay, low-level residuals/limit cycles, sample peaks and reconstructed
between-sample peaks. Establish reconstruction error with a converged reference.
Treat desired character and unwanted artifacts separately; do not suppress every
nonlinear product or introduce a blanket denoiser/noise gate.

Each run emits machine-readable metrics, configuration/seed, plots and small
input/output/residual WAV examples. Automatically retain and minimize worst cases
so they become understandable regression fixtures. This sample-based analysis
can run on a busy machine; wall-clock performance measurements remain separate.

## 2. Search states and parameter interactions, not only steady tones

- Rates: supported endpoints, common intermediate rates and fractional library
  rates. Frequencies: deep bass through near Nyquist, including filter/control
  boundary cases. Sweep Q, level, threshold/knee/range, amount/punch and all timing
  controls. Use targeted corners and seeded space-filling searches instead of an
  impractically large Cartesian product; refine around measured worst cases.
- Signals: silence, impulses/steps, sine and multitone/sweep stimuli, deterministic
  noise, level changes, repeated kick-like bursts over held bass, asymmetric and
  opposite-polarity stereo, explicit link groups and multistage chains.
- Events: amount/punch ramps and reversals, rapid repeated targets, enable after
  a long zero-amount interval, signal changes while bypassed, long decays, resets,
  and proposed structural transitions. Schedule events by admitted frame index.
- Re-render identical stimuli/events through different windows, backpressure and
  budgets. Require identical output/control trajectories where the streaming
  contract promises them; do not let window boundaries move the events.

First collect a baseline, then declare explicit per-artifact engineering budgets
before tuning behavior. Hard invariants include finite results or a named fault,
exact bypass, bounded control gain and correct frame/latency accounting. Spectral
and transient budgets must state their domain and analyzer floor; regression
ceilings are not universal audibility thresholds. Keep failures visible rather
than raising limits silently to fit each candidate.

## 3. First behavior target: re-enable without stale histories

Execution note (2026-12-12): clean baseline-v2 exports 732 deterministic cases;
the renderer binary is preserved under `build/contour-artifacts/baseline-renderer`.
Before bypass tuning, freeze [budgets-v1](../../tools/audio-artifacts/budgets-v1.json):
tracked-reference error <=2e-6 FS, exact bypass/window/endpoints, independent meter
accuracy and unchanged-law bitwise regressions. These are scoped engineering
criteria, not universal audibility limits. Nonsteady windows (half-window gain
drift >.001 dB) cannot establish stationary distortion/DC. The search also exposes
strong folded-product candidates for near-Nyquist bands with microsecond controls;
response-matched converged references and any necessary mechanism remain open.

The original zero amount froze unused band/envelope histories. Re-enabling after
the input changes can resume a stale filter phase and stale energy estimate.
Reproduce and quantify this before selecting a replacement policy.

Compare frozen state, continued band/detector tracking with exact dry output,
and a bounded warm-up/fade policy. Define what happens to pending ramps, reset,
global bypass and startup. A warm selected effect may cost CPU while bypassed;
an unselected effect must remain free. Preserve exact dry samples during bypass.
Pick the policy using measured re-enable transients, onset response and declared
resource costs, not the assumption that zeroing all state is always cleaner.

Execution: default tracking removes all 18 retained re-enable errors (worst old
error .028643202 FS); 714 other outputs remain byte-identical. Explicit freeze
remains available. ART-AN-R1..R5 repairs harden configuration/matrix acceptance,
budget wiring, reference convergence and content-bound resume provenance. All
23 analyzer/integrity calibrations pass and have independent repaired source
disposition. Final report, profile and mutation evidence remains active below.

## 4. Structural changes: review a transition API before implementation

Promote/reuse the existing test-only transition work after reviewing a real
caller that changes frequency/Q/profile on excited audio. First compare two
independently stable prepared banks with explicit caller-backed state and a
bounded output crossfade. Do not assume arbitrary coefficient interpolation
preserves stability, or that resetting state removes a discontinuity.

Query extra state/scratch; specify old/new plan lifetimes, fade endpoints,
optional warm-up, busy/retarget policy, failed preparation, cancellation/reset,
startup/drain and frame-accurate admission. Test identical-configuration unity,
phase cancellation/dips, peaks and modulation during the fade. A crossfade is a
candidate strategy, not a universal transparency guarantee. Package the reusable
transition wrapper independently; keep its two-bank cost absent when unselected.

## 5. Headroom and causal attack limits

Measure overshoot and reconstruction peaks first, including multistage processing
and transitions. Add reusable metering and explicit output/headroom policy before
choosing protection. Preserve float headroom and avoid silent normalization.
Any limiter is an optional separately tested component; it must not mask unstable
states, NaNs or invalid parameters. Test its effect on punch and its own artifacts.

Quantify attack attenuation when an onset arrives during existing reduction.
Zero-lookahead processing cannot know about the onset before it arrives. Improve
the causal response where measurements support it. If advance knowledge is
needed, compare an optional lookahead detector/delay with explicit caller-owned
buffer, latency and startup/drain accounting, retaining a zero-lookahead path.
Inspect pre-attack gain movement as well as the recovered attack.

Only add oversampling/resampling if alias measurements justify it. A runtime
resampler/interpolator, meter, transition helper or protection stage built for
this work must be an independently usable library component with explicit
dependencies, queried storage and streaming semantics. Offline reference tools
need not become runtime dependencies.

## 6. Close the loop

Analyzer review correction (ART-AN-R2/R4, 2026-12-12): version 2 preserves all
hard/numerical/regression limits. Half-window mean gain difference is modulation
asymmetry, not proof of settling for coherent multitone signals. Require three
consecutive full-period closures; supplemental steady renders also receive a
40-time-constant horizon informed by actual band/Contour poles and controller
times. Keep all 594 periodic primary windows classified as startup rather than
quietly treating them as settled. Record actual
input cycle mismatch separately; do not mask it with an unjustified gain bound.
Peak references compare direct long-double finite-record sinc interpolation at
searched/refined candidates with Fourier padding/grid estimates on the same
interval, plus wider real neighboring context. These remain finite estimates,
not independently certified global maxima or upper bounds.

For each proposed behavior change: API review with a concrete caller; reproduce
the measured problem; implement one change; compare against the baseline over
the full retained matrix; inspect regressions as well as improvements. Freeze
small worst-case regressions, prove them with meaningful mutations/failing-first
evidence, and run the applicable host/sanitizer/FMA/portable checks plus fresh
independent review. Produce matched-level listening examples with the report,
leaving the owner's preferred texture/voicing decision separate.

Suggested order: measurement harness and worst-case baseline; zero-amount
re-enable; structural transitions; peak metering/headroom; then optional
protection, lookahead or oversampling only where the evidence calls for them.

## 7. Execution and remaining scope

The [measured report](../../research/projects/contour/artifact-validation.md)
records the evidence and tool identities. Runtime tracking bypass, caller-backed
two-bank transitions, independent metering and WAV observation are implemented
and gated. Analyzer review ART-AN-R1..R5 has repaired source dispositions.
Both final reports pass: 732 primary / 594 supplemental cases, zero declared
violations, all 24 / 12 retained reconstruction checks converged. All 19 runtime/
analyzer mutations are killed; normal restored GCC confirmation passes (89
native cases, 23 Python calibrations, CLI and 83 parser corpus replays). Six
affected library gates, selected FMA/sanitizer/optimized checks, parser campaigns
and all four QEMU executions pass. These numerical budgets do not declare
unbudgeted perceptual products acceptable.

The alias reference now justifies investigating an optional antialias mechanism:
extreme near-Nyquist/microsecond modulation produces substantial folded products.
This remains an open engineering item, not an owner-approved deferral or desired
character. A runtime oversampler/modulation-bandlimited path needs a separate
caller/API review, queried buffers, explicit latency/startup/drain, passband and
alias budgets, and converged comparisons preserving intended control behavior.
Do not silently reject existing settings or treat default timing as a universal
antialias safeguard. Causal attack limits are quantified with default/faster
existing controls; no automatic default retune, limiter or lookahead was inferred.

The owner's preferred texture and perceptual artifact ceilings remain subject to
listening. Objective quality work and open alias control are not replaced by
that listening step. Quiet-machine CPU baselines remain blocked by the benchmark
guard; other validation continues and no throughput claim follows from smoke.

Timing attempts: the shared guard refuses at load 13.23 against 1.00 even
without builders; a final retry refuses at 9.96 with other CMake/Ninja builders.
The exact new-library skill requires "Take numbers only on a
quiet machine"; no benchmark or before/after timing result is claimed. This is
an observed blocker, not permission to omit feasible correctness work.
