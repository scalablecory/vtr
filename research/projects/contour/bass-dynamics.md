# Bass punch and sustained boom: Contour integration analysis

2026-12-12. Baseline: `39bc8141`. Owner request: analyze separating bass punch
from sustained boom and how it integrates with Contour. This is a design proposal
with retained analytic/numerical probes, not an implemented production effect or
a listening result. [Owning plan](../../../plan/adhoc/smartvektor-patents.md),
[earlier improvement study](../smartvektor/beyond-patents.md).

Subsequent implementation/evidence is tracked in
[bass-dynamics-implementation.md](bass-dynamics-implementation.md); the analysis
below retains its original proposal/reference scope.

## Recommendation

Add an optional feedforward dynamic bass band after the existing static contour
and extra EQ bands, before whole-profile dry/wet strength and output gain. Keep
its filter poles fixed during processing and vary a bounded output gain. Use
linked fast/slow power estimates to distinguish rising energy from sustained
energy. Begin the comparison with attenuation of excessive sustained energy and
relief of that attenuation during attacks. Positive attack boost is a separately
evaluated option with extra headroom requirements.

This changes relative attack/body balance. It does not separate kick and bass
instruments, identify unwanted room resonances from a file, or establish the
origin of the original ZO's character. Long sustained bass notes may be desirable.
Threshold, affected range and preferred amount need listening comparisons.

## Placement in the actual code

The current [model](../../../libraries/media/contour/include/vtr/contour/model.hpp)
prepares four fixed sections. The [WAV composition](../../../examples/contour-wav/app.hpp)
appends peaking sections and binds one `audio_process::cascade`, which performs
section evaluation, dry/wet blending and final gain in its frame loop. It writes
float32 output and the app currently processes that buffer in place.

Proposed flow, not current API:

```mermaid
flowchart LR
  X[Float32 input] --> T[Static Contour and extra EQ]
  T --> D[Dynamic bass band]
  T --> E[Linked fast and slow power estimates]
  E --> K[Bounded gain curve and smoothing]
  K --> D
  D --> M[Whole-profile strength and output gain]
  X --> M
  M --> Y[Float32 output]
```

Detect the signal actually entering the dynamic stage, after static EQ and before
dynamic gain, with no feedback from its reduced output. This makes thresholds
respond to the selected bass contour. A pre-EQ or external sidechain can be a
later explicit selection; do not switch detector placement implicitly.

Do not automate `contour::controls::bass` as the compressor gain. That control
changes an interacting sixth-order circuit reference, rather than one isolated
gain, and preparation is cold-path work. Current coefficient borrows also remain
immutable during processing. The new dynamic band needs its own reusable state.

To insert it in this position, factor shared frame orchestration from static
cascade arithmetic in `audio-process`, with an optional serial wet-stage
composition. The new path should keep wet intermediate samples in binary64,
blend against the still-unmodified input frame, validate every output channel,
then convert to float32 once. Two public float32 processors in sequence would
introduce an extra rounding boundary and place the new stage outside the present
whole-profile blend unless the orchestration changes.

Retain the existing static path and its behavior when dynamics is unselected.
At whole-profile strength zero, skip all wet arithmetic, including dynamics,
preserving the prior overflowing-wet bypass regression. A dynamics amount of
zero must also have explicit identity semantics. These are fixed-configuration
paths initially; live enable/range/frequency changes need a defined state policy.

## Audio band: fixed state, changing output gain

For channel c, let v be the post-EQ sample and B a fixed normalized bass basis:

```text
b_c[n] = B(v_c)[n]
u_c[n] = v_c[n] + (g_group[n] - 1) * b_c[n]
```

At g=1, return v directly. This avoids an independently designed highpass and
lowpass pair whose sum might color the neutral signal. It also avoids moving
filter poles whenever gain changes. Exact neutral reconstruction alone does not
make every choice of B suitable.

Recommended first basis is a normalized second-order bandpass for a selected
boom range; a first-order lowpass is an alternative bass-shelf mode. Their analog
references, prewarped before bilinear preparation, are:

```text
B_bell(s)  = (Omega0/Q)*s / (s*s + (Omega0/Q)*s + Omega0*Omega0)
B_shelf(s) = Omega0 / (s + Omega0)
Omega0 = 2*Fs*tan(pi*frequency/Fs)
```

For these exact reference bases, Re(B)=|B|² on the frequency axis. Thus for frozen
g in [0,1], `|1+(g-1)B|² = 1+(g²-1)|B|²`, between g² and 1. Existing
`filter-design::bilinear` can prepare the order-one/two sections; expose named
basis constructors there, rather than embedding coefficient math in Contour.
Validate rounded stored sections and frequency/Q limits independently.

This frozen-gain frequency property is not a dynamic sample-peak guarantee.
Filter states and time-varying multiplication can produce overshoot and new
spectral components. The band is a shaping stage, not an output limiter.

The retained [probe](bass_dynamics_probe.py) checks 36,900 combinations across
six rates, two bases, three cut gains and a frequency grid. No sampled static
bound violation occurs. As a negative control, replacing B with a generic
two-pole Butterworth lowpass produces **+0.9691 dB** unintended gain around
169.72 Hz for a nominal band gain of 0.5 and 120 Hz corner at 192 kHz.
That is a counterexample to an alternative proposed split, not a bug in current
Contour. These are reference formulas, not tests of future stored coefficients.

## Detection and gain policy

For each explicit link group, use the mean of channel powers of the selected
band, never the square of a waveform sum:

```text
p[n] = sum(b_c[n]*b_c[n]) / channels_in_group
E_fast[n] = a_fast*E_fast[n-1] + (1-a_fast)*p[n]
E_body[n] = a_body*E_body[n-1] + (1-a_body)*p[n]
a = exp(-1/(tau*Fs))
```

These initial reference envelopes have symmetric one-pole time constants. Peak,
hold, or separate attack/release detectors are alternatives to compare, not
interchangeable implementations with the same time labels [S1]. Mean-square
linking handles opposite-polarity stereo and gives a shared gain within a group.
It preserves the interchannel relation of the affected band; it does not promise
an unchanged broadband image for arbitrary different left/right spectra.
Stereo can share one group; surround mappings must be explicit and validated.

Estimate an onset amount o in [0,1] from the fast/body energy ratio, with a
declared power floor, sensitivity, and smoothing. Suppress control action below
the floor without gating audio. Define level as `10*log10(power)` relative to
per-channel constant-unit RMS power: a full-scale sine reads -3.0103 dBFS in this
convention. Do not confuse these thresholds with sample peak or LUFS.

One candidate control law is:

```text
D = clamp(soft_knee_reduction(body_level, threshold, ratio), 0, range_db)
target_gain_db = -amount * (1 - punch_preserve * o) * D
gain_db = smooth(target_gain_db, declared engage/recovery time constants)
g = 10^(gain_db/20)
```

`amount` and `punch_preserve` are continuous [0,1]. For the proposed cut-first
mode, bounded targets and convex smoothing keep gain_db in [-range_db,0]. A
preservation setting changes how quickly existing reduction can be relieved;
it does not add positive gain above the static contour. A separate attack boost
would be an expansion feature with its own bound and artifact tests.

Use feedforward control so reducing the audio does not cause the detector to
undo its own decision. Keep the gain computer, envelope estimator and smoothing
as separate pieces. Extreme finite wet values need checked power arithmetic or
a specified scaled estimator; silently saturating an overflowing detector is
not a valid way to hide a processing fault.

## Measured constraints on the simple reference model

The probe derives the steady envelope ripple of a sine after squaring and a
one-pole power smoother. At 48 kHz:

| Tone | 5 ms tau | 20 ms tau | 80 ms tau | 150 ms tau |
| --- | --- | --- | --- | --- |
| 20 Hz | 6.335 dB | 1.717 dB | 0.432 dB | 0.230 dB |
| 40 Hz | 3.371 dB | 0.863 dB | 0.216 dB | 0.115 dB |

These are peak-to-peak **detector level** variations on a steady sine, not measured
output distortion or a preferred compressor setting. A separate 48,000-sample
recurrence simulation agrees with the 40 Hz/5 ms analytic value to
2.34e-5 dB; an independent complex-response calculation also agrees. Maximum
variation in this ripple grid across the six tested rates is 0.00147 dB rounded
up. The probe does not model a complete transient classifier or nonlinear stage.

Consequently, a very fast simple detector can treat each bass cycle as new
energy. Gain smoothing, threshold/knee and onset logic affect how much reaches
the audio. Compare slower power estimation, peak/hold or improved envelope
estimators using distortion measurements. Do not select an ultra-fast detector
solely because its time label sounds suitable for punch.

There is also a recovery constraint. Starting at -6 dB gain and immediately
requesting 0 dB, a one-pole dB smoother with 15 ms tau still applies **-4.30 dB
after 5 ms**. Even 5 ms tau leaves -2.21 dB. An isolated note from reset may
retain its initial attack; a kick arriving over already-compressed bass may
remain attenuated. No zero-lookahead setting guarantees unchanged attacks in
both situations. An optional declared lookahead can trade latency/storage for
earlier control, but it is not part of the first causal candidate.

## Streaming contract and costs

- One interleaved input/output frame suffices in the causal mode, with no added
  buffering latency. The filters/detectors have their own response delay. No
  FFT window, whole-track analysis, or host/device I/O is required.
- A normalized two-state band needs C `section_state` objects. The reference
  controller needs three doubles per link group: fast power, body power and
  gain_db. Hold/different detector modes must query their additional state.
- A combined frame adapter can use 2*C+G double scratch values for wet audio,
  band samples and linked energy. For stereo/one group this is 40 bytes of
  scratch, plus 32 bytes band state and 24 bytes controller state, excluding
  coefficients, descriptors, maps, existing EQ state and object/span fields.
  These are proposed layout counts, not measured production footprints.
- Query exact counts, checked byte sizes and alignment before binding caller
  storage. Unselected dynamics adds no state, buffers or recurring work to the
  basic profile; static selection should retain that property.
- Advance all linked channels/detectors once per admitted frame, independently
  of block size. Empty, backpressured or budget-exhausted calls do not advance
  them. Reject nonfinite input before mutation; retain frame-atomic output and
  the existing admitted/committed distinction on arithmetic failure.
- Add stage/group/channel context to sticky faults. Preserve span/coeff/state
  lifetime and alias rules; test reset and rebind. New rates require preparation
  and an explicit state reset/migration policy.
- Zero-extended tails run through both EQ and dynamics; the dynamic band's own
  stored state can contribute a tail. Keep the caller's explicit finite tail
  policy. No claim of finite exact IIR settling is made.
- Reference per-frame logarithms/exponentials may dominate the current small
  cascade's cost. Benchmark before choosing optimizations. Any lower control
  rate must follow absolute frame indices, interpolate deliberately and have
  error budgets; process-call boundaries must not change the sound.

All external rates remain 10,000-192,000 frames/s, including fractional rates in
library preparation. Internal state/arithmetic remain binary64; external samples
remain float32. The default causal candidate introduces no lookahead buffer.

## Reusable components and app changes

| Piece | Responsibility | Integration |
| --- | --- | --- |
| `filter-design` | Named normalized bandpass/one-pole basis preparation | Reuse existing checked bilinear section preparation |
| `signal-filter` | Fixed band/cascade arithmetic | Reuse caller-owned section states and evaluate/validate |
| Proposed `signal-envelope` | Power/peak estimators with explicit timing conventions | Independent of Contour, files and channel policy |
| Proposed `gain-curve` | dB knee/threshold/ratio/range computation | Independently usable memoryless primitive using fmath |
| Proposed `audio-dynamics` | Group linking, detector/gain state, dynamic-band processing | Composes the primitives with queried caller storage |
| `audio-process` | Shared frame orchestration and optional serial wet stages | One admission/commit boundary; binary64 intermediates |
| `contour` | Preset/control policy and selected composition | Existing bass/treble default plus opt-in dynamics controls |
| `examples/contour-wav` | Text settings, owned allocations and rendering | Query full selected workspace; share code with memory-I/O twin |

These component names/APIs are proposals. Follow the
[streaming design](../../../design/streaming-filters.md); do not add a private
Contour scheduler or claim the broader rate-changing/DAG runner is implemented.
The sidechain is internal to one serial audio stage, so this effect does not
require a generic multi-branch graph scheduler first.

Candidate controls include band frequency/Q, threshold/ratio/knee/range, stage
amount, punch preservation, detector time constants and gain engage/recovery.
Their units and bounds belong in descriptors; there is no 32-position control
limit. Begin with one configured bass band, keeping storage/indexing general
enough for a caller-bounded span of dynamic bands. No multi-band implementation
or settings are claimed by this analysis. Extra bands change detector placement
and interactions and require explicit composition order.

The current WAV parser accepts none of these proposed dynamics settings.
Extending it must retain unknown/duplicate-key rejection, checked capacity,
fuzz seeds, and exhaustive failure handling. Update `settings`, preparation,
full selected workspace requirements, main's allocations, `render`, CLI tests
and shared memory-source/sink simulation together. Keep the current default
configuration on the existing static path until a new voicing is selected.

## Next experiments and acceptance

Prototype the independent envelope/gain/band primitives in a hosted reference
before promoting a dynamic stage. Compare current Contour against:

1. Fixed broad bass reduction, to identify whether a simple tonal change suffices.
2. Slow sustained-level reduction alone.
3. The same reduction with onset relief.
4. Optional bounded positive attack boost as a distinct experiment.

Use fixed level matching and randomized comparisons over complete excerpts,
with raw peak/crest-factor reports. Test isolated kicks, rapid repeats, bass
already above threshold when a kick arrives, held/swept notes, bass chords,
tremolo, dense mixes, quiet material and long silence. Do not label a detector
as an instrument separator or count synthetic evidence as listener preference.

Required numerical/integration evidence includes steady sine gain ripple/THD,
two-tone IMD and modulation sidebands; frozen-gain response and phase; burst/tail
behavior and overshoot; opposite-polarity/one-sided stereo and explicit surround
groups; rate and partition invariance; control interruptions; bypass/identity;
storage exhaustion, alias and nonfinite/overflow faults; allocation positive
controls and meaningful killed mutations. Select artifact limits before tuning.
Every shipped primitive needs its own docs/examples/benchmarks/gates and fresh
independent review. Existing quiet-performance and ZO-calibration gaps do not
prevent this design analysis, and are not closed by it.

## Sources and reproducibility

```sh
python3 research/projects/contour/bass_dynamics_probe.py
```

The probe uses Python standard library reference arithmetic only. It does not
run Contour audio, allocate under the library contract, or implement a complete
dynamics processor. No PDFs are added to the repository.

- S1: Giannoulis, Massberg and Reiss, 2012, [Digital Dynamic Range Compressor Design—A Tutorial and Analysis](https://joshreiss.github.io/documents/2012/GiannoulisMassbergReiss-dynamicrangecompression-JAES2012.pdf), especially level detection, gain computation and time definitions.
- S2: Wishnick, 2014, [Time-Varying Filters for Musical Applications](https://www.dafx.de/paper-archive/2014/dafx14_aaron_wishnick_time_varying_filters_for_.pdf), realization/interpolation issues. Fixed-pole output weighting avoids requiring live pole interpolation in this candidate; it does not prove arbitrary modulation is transparent.
- S3: Fontana and Karjalainen, 2001, [Magnitude-Complementary Filters for Dynamic Equalization](https://www.dafx.de/paper-archive/2001/papers/fontana_a.pdf), relevant background for controlled equalizer gains. The particular basis algebra and counterexample above are explicitly evaluated by the retained probe.
