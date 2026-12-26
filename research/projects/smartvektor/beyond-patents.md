# Improving the enhancement beyond the patent reference

2026-12-11. Owner request: improve the implemented SmartVektor path beyond the
patents. This is a prioritized research/design proposal, not a claim that these
effects exist in the library or that any setting has won a listening comparison.
It extends the [owning plan](../../../plan/adhoc/smartvektor-patents.md) and
[recursive component study](../smartvektor-components.md). Baseline: `55a713fc`.

## What the current code can and cannot explain

The public model prepares a fixed linear four-section cascade from hypothetical
component values. It changes magnitude, phase and decay; it cannot generate new
harmonics or signal-dependent compression. Its bass/treble controls, appended
peaking bands and dry/wet strength already work. They are useful comparison
anchors. A preferred new voicing need not reproduce the original ZO, while claims
about that device's character still require identification and calibration.

The strongest next hypothesis for the owner's visceral texture is some mixture
of spectral balance, bass envelope and controlled nonlinear coloration. None has
been established as the cause. Treat them as independently switchable experiments
so listening can identify the useful contribution. Hiss and random drift are not
selected substitutes for that character.

## Priorities and concrete mechanisms

| Priority | Candidate | Expected benefit to test | Principal failure to exclude |
| --- | --- | --- | --- |
| 1 | Comparison renders with fixed loudness matching and artifact reports | Select a preferred sound without accidental output gain dominating the comparison | Gain pumping during playback, unequal peaks, clipping or normalization hiding dynamics |
| 2 | Band-limited texture path: gentle saturation, adjustable drive/asymmetry and parallel amount | Bass body and level-dependent texture while retaining clean high-frequency detail | Aliasing, intermodulation, DC, unwanted transient flattening and altered crossover response |
| 3 | Bass dynamic EQ with separately controlled attack/body and linked channel detection | Preserve initial kick impact while restraining sustained boom and excessive boost | Pumping, detector ripple on low notes, exaggerated clicks and stereo image movement |
| 4 | Profile-level contour strength and richer shelf/peak controls | A predictable trajectory from bypass to the selected tonal balance | Phase cancellation in blends, unintended gain changes and excessive resonance |
| 5 | Public live-control trajectories and state-aware transitions | Useful interactive knobs with repeatable behavior across block sizes | Zipper noise, state discontinuities, unstable modulation and cold-bank settling dips |
| 6 | Playback-specific voicings and optional virtual bass | Useful bass on both capable headphones and bandwidth-limited speakers | Replacing real bass impact with muddy harmonics or pitch-tracking errors |

Dynamic EQ is an established approach; attack/release and band level determine
how the equalization responds over time [S1]. The proposed attack/body controls
and channel-linking policy still need their own specification and tests. Begin
with causal peak/RMS envelopes and bounded gain curves. Spectral source separation
is a later experiment with greater window, latency and complexity costs.

The subsequent [Contour bass-dynamics analysis](../contour/bass-dynamics.md)
specifies a candidate fixed-pole band, linked detection and onset relief, and
maps it onto the actual frame/caller-storage code. Its retained probes quantify
detector ripple, crossover overshoot and causal recovery limitations. This
supplies design evidence; it does not implement the effect or select a voicing.

For texture, compare smooth symmetric and asymmetric curves at a declared dBFS
drive reference. First test a low-frequency parallel branch, including its band
reconstruction and polarity. An asymmetric curve may require DC removal. Extend
to a bounded-memory saturation/recovery model only if a memoryless curve fails
the preference test. A whole mixed music signal is not a single instrument:
nonlinear processing generates intermodulation as well as harmonics.

Evaluate fixed-ratio oversampling and antiderivative antialiasing for the chosen
curves. Nonlinear waveshaping produces harmonics beyond Nyquist; antialiasing
methods reduce the resulting folding [S2]. ADAA also affects small-signal response
and delay. Oversampling adds filter response, memory and latency. Neither earns
an alias-free or transparent claim without measurement. Oversample the selected
nonlinear branch; keep the current patent contour at its supported external rate.

Virtual bass deserves a separate playback profile. Research separates tones and
transients and weights generated harmonics for small-speaker bass perception
[S3]. This can help limited speakers, but does not establish the desired original
ZO texture or restore physically absent low-frequency output. Start simpler;
pitch tracking of a polyphonic mix is not the default.

## Strength: an observed design limitation

The current unit-gain blend is `H_s(f) = 1 + s*(H(f)-1)`. This is a complex-vector
blend, rather than interpolation of dB magnitude. Therefore intermediate strength
does not guarantee a magnitude between those of dry and fully processed audio.
An equal-power crossfade would not generally solve correlated-signal phase mixing.

The retained [response probe](strength_probe.cpp) reads the actual prepared
coefficients and evaluates six rates, nine bass/treble pairs and 1,001 frequencies
per configuration: **48,048** sampled cases below half the rate. It analytically
minimizes the blend magnitude over continuous strength for each frequency. Largest
sampled dip below both endpoints: **0.15720217 dB**, at 11111.25 Hz a rate, 22.0898625 Hz,
bass 0.0990990991, treble 0, strength 0.503111687. Dry is 0 dB, wet -0.00388987801 dB and
mixed -0.161092048 dB: below its hill the bass circuit turns the phase and no longer
lifts. It is evidence of the mapping property, not of an audible problem. The finite
frequency/control grid is not a worst-case bound.

Reproduce with:

```sh
python3 tools/probe.py research/projects/smartvektor/strength_probe.cpp
```

Keep the existing low-level blend semantics explicit. Add a profile-level mapping
that prepares intermediate tonal targets, initially by scaling the target dB
curve and fitting validated stable sections. Preserve exact bypass at zero and
the selected endpoint at one. Cutoff, Q, dynamics and texture need their own
trajectories; a single multiplication is not a universal strength law. Expose
their individual parameters and an optional global macro, retaining the default
bass/treble controls and arbitrary user-configured bands.

## Better digital behavior and protection

Compare the patent's plain bilinear mapping with frequency-aware preparation or
direct digital response fitting, especially near Nyquist and at 10 kHz input.
The EQ literature covers digital designs and matching analog responses [S1].
Keep the exact reference path available when evaluating a deliberately different
voicing. No technique restores frequencies absent above the input Nyquist limit.

For moving controls, smooth gain in dB and frequency logarithmically. Compare
state-variable realizations, state projection and warmed crossfades rather than
assuming fixed-filter stability validates modulation. Simper's trapezoidal SVF
derivation provides a candidate realization [S4]; arbitrary parameter movement
still needs excited-signal and state-growth tests. The earlier cold-bank settling
finding remains relevant. Linear-phase FIR is not an automatic quality upgrade:
assess pre/post-ringing and latency against the transient target.

Provide peak/true-peak and loudness metering separately from optional protection.
Use BS.1770 and EBU test material for the supported conformance scope [S5]. A
lookahead ceiling processor is an explicit selectable stage with declared delay;
integer clipping rejection and float output headroom remain visible. Shared
channel gains should use explicit link groups. Do not make an automatic limiter
the source of the desired texture.

Comparison loudness matching should use a fixed gain per rendered excerpt.
The hosted WAV tools may reread finite files to compute gated integrated loudness
without storing a whole track. A bounded-memory live meter must state whether
gating is exact, two-pass, or approximate; do not silently claim an exact infinite-
stream integrated measurement from an unspecified finite histogram. Matching
levels for evaluation does not require AGC in the production processor.

## Reusable components below the enhanced profile

Names are provisional, consistent with the earlier component proposal. Only the
existing WAV/conversion/design/cascade/model components are already packaged.

```text
enhanced profile / preset policy
  parametric-eq -> filter-design -> signal-filter, fmath
  audio-dynamics -> envelope detector, gain-curve primitives -> fmath
  waveshaper -> curve/antiderivative primitives -> fmath
    optional antialias adapter -> resample -> signal-fir, FIR preparation
  audio-meter -> weighted energy / gating, true-peak interpolation
    -> signal-filter, resample / signal-fir
  audio-control -> ramps / event timeline -> fmath
  stream-filter composition -> checked workspace, signal-delay, progress contract
```

Detectors, gain computers, curve math, FIR/resampling and delay facilities must be
independently usable/shippable pieces, not helpers buried in SmartVektor. Reuse
existing foundations after checking their APIs. Disabled stages must impose no
extra buffers, state banks or recurring work on the basic contour.

Every selected stage queries caller storage/alignment, window requirements,
latency, rate relationship and tail policy. Serial delays add; parallel branches
require compatible time bases and explicit alignment. Delay alignment alone does
not remove IIR phase differences. Fixed-ratio stages should use exact phase/rate
accounting. External float32 remains 10,000-192,000 frames/s, with binary64
internal arithmetic where justified. Internal oversampled rates need explicit
support and checked sizing. No library allocation or whole-stream dependency.

## First experiment and acceptance

First prepare a reproducible comparison app using the existing WAV path and
fixed per-excerpt level matching. Then build the reusable antialias/texture
primitives and compare the baseline with added texture. Once the separate bass
dynamics stage is available, extend this to four variants: baseline, texture,
dynamics, and texture plus dynamics, holding the underlying contour fixed.
Evaluate alternate contours separately so each contribution is identifiable.
These are proposed experiment controls, not currently
accepted text-config keys. Choose preset voicing after listening; do not silently
change the existing default or invent a production ZO calibration.

Before a candidate becomes a default, record:

- Blind, fixed-level preference over varied music, including sparse bass, dense
  polyphonic passages, acoustic transients and already compressed material.
- Level/frequency sweeps, two-tone and multitone IMD, folded alias energy, DC,
  impulse/burst decay, sample/true peak, crest factor and low-level/silence behavior.
- High-rate reference comparisons with documented filters and delay alignment;
  they are reference approximations, not mathematical ground truth.
- Full sample-rate/control coverage strategy, including near-Nyquist boundaries,
  moving/interrupted controls, seek/reset, tails and different block partitions.
- Allocation/storage failure, backpressure and bounded-progress tests, instrumented
  allocation checks, meaningful killed mutations, independent review and all
  component gates. Choose artifact limits before tuning to pass them.

Synthetic tests can characterize artifacts now. Listening selects the preferred
new sound; original-unit measurements are only necessary for original-unit
fidelity claims. No new sound-quality winner is claimed by this research.

## Sources consulted

- S1: Välimäki and Reiss, 2016, [All About Audio Equalization: Solutions and Frontiers](https://acris.aalto.fi/ws/portalfiles/portal/9936551/applsci_06_00129.pdf), especially digital response design and dynamic equalization.
- S2: Parker, Zavalishin and Le Bivic, 2016, [Reducing the Aliasing of Nonlinear Waveshaping Using Continuous-Time Convolution](https://www.dafx.de/paper-archive/details/vem_XXF5qBbfiWOH2RVVAA), paper abstract/record and indexed PDF extracts. Full PDF retrieval failed; no claim of reading it in full.
- S3: Moliner, Rämö and Välimäki, 2020, [Virtual Bass System With Fuzzy Separation of Tones and Transients](https://www.dafx.de/paper-archive/2020/proceedings/papers/DAFx2020_paper_40.pdf), with [audio examples](https://research.spa.aalto.fi/publications/papers/dafx20-vbs/). Examples were located, not auditioned.
- S4: Simper, 2013 with later corrections, [Linear Trapezoidal Integrated State Variable Filter](https://cytomic.com/files/dsp/SvfLinearTrapOptimised2.pdf). PDF text extraction is partly garbled; used as a realization reference, not copied code or proof of arbitrary-modulation stability.
- S5: [ITU-R BS.1770-5](https://www.itu.int/rec/R-REC-BS.1770-5-202311-I/en) and [EBU Tech 3341, November 2023](https://tech.ebu.ch/docs/tech/tech3341.pdf), measurement definitions and conformance material.
