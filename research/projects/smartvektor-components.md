# SmartVektor: recursive component research

Observed: 2026-12-10, repository baseline 1d40f19, on branch
`research/smartvektor-patents`. This is a researched implementation proposal, not
an accepted architecture decision or an implementation claim. Component names
are provisional. See the [living plan](../../plan/adhoc/smartvektor-patents.md).

Naming follow-up, 2026-12-11: the owner selected **Contour** (`contour`) for the
evolving engine. SmartVektor remains an inspiration and historical research topic;
the proposal's engine labels below now use Contour. See the
[source/package rename map](smartvektor/contour-rename.md).

Follow-up, 2026-12-10: the owner requested reusable connectable streaming filters,
with this EQ as the first consumer. The [streaming design](../../design/streaming-filters.md)
and decision [0045](../../design/decisions/0045-connectable-streaming-filters.md)
extract a generic `stream-filter` component below the audio adapter. This updates
the initial eight-component study to nine proposed components.

## Start with the algorithm

The [patent reading](digizoid-smartvektor.md) identifies frequency-selective input
attenuation, an inverting gain stage, interacting feedback networks and optional
treble contouring. The digital implementation must account for the whole feedback
system; translating each drawn box into a processor with an inserted sample delay
would change that system. Derive the closed-loop transfer function or an equivalent
state-space model before selecting its discrete realization. Component values and
measurements of the original product are still missing.

The [loaded ideal reference](smartvektor-hardware.md#factored-order-and-fixed-setting-stability)
is generically sixth order before cancellations. This can guide an offline
three-SOS/state-space comparison without requiring a general polynomial/root
solver in every deployed consumer. It does not turn patent blocks into independent
EQ bands or establish the production BOM. Continuous strength needs a documented
response surface; the original manual's "continuous" mode only scans 32 uneven
settings. Its minimum contour is not established as unity bypass.

There are two distinct deliverables to compare:

1. A patent-inspired linear reference, with stated component/model assumptions.
2. A general parametric contour engine, with freely configured band counts and
   continuous strength, shipping with a built-in ZO-style bass/treble default.
   The default's mapping from strength to frequency, gain and Q is configuration
   policy, not a property of a generic filter kernel.

The second is useful without claiming it reproduces the first. Compare their
frequency response, phase and transient behavior before assuming equivalence.
Additional saturation or dynamics is a separate, evidence-dependent experiment.

Proposed runtime flow:

```text
caller float32 windows
  -> configured contour stages (retained state; no whole-track analysis)
  -> optional explicitly selected texture/protection stages
  -> caller float32 output

parameter descriptors + strength + sample rate
  -> validated physical parameters
  -> smoothed control timeline / prepared filter transitions
  -> coefficients and state in caller-provided storage
```

This does not require an FFT, a device driver, a file decoder or external-rate
conversion. At 10 kHz the Nyquist frequency is 5 kHz: a requested 10 kHz treble
band cannot be implemented there. Define an explicit reject/adapt policy for
out-of-band preset controls; supporting the sample rate cannot restore absent
bandwidth. Do not silently move all requested frequencies.

## Existing foundations to reuse

Verified in this checkout, rather than inferred from library names:

| Existing component | What is present | Use and boundary |
| --- | --- | --- |
| `fmath` | Freestanding constexpr double `sin`, `cos`, `exp`, `expm1`, `log`, `log1p`, `pow`, `sqrt`, `atan2`; depends on `wide` | Coefficient preparation, frequency/gain scaling and time constants. No duplicate math hidden in SmartVektor. Float audio does not require float transcendental implementations. |
| `linalg` | Small fixed-size double matrices, QR, SPD factorizations; no pivoted general LU | Useful for reference fitting and an eventual state-space route. Do not use an SPD solver for a general circuit matrix. |
| `buffer` | Byte leases, slices, bounded chains and release callbacks | Optional integration adapter. The synchronous DSP core can borrow typed spans without forcing leases, reference counts or allocator ownership. |
| `allocators` | Memory providers/arenas; `align_up` in `provider.hpp` | The caller may use these to obtain memory. DSP must not call their allocation APIs. Their unchecked alignment expression is not a complete checked storage-layout query. |
| `core`, standard freestanding headers | Core assertions/containers; `span`, `expected`, fixed arrays available by repository policy | Reuse existing essentials. No replacement standard library or new allocation framework. |

Sources: the components' READMEs and CMake files, `allocators/provider.hpp`,
decisions 0006, 0009, 0010, 0033 and 0035. These findings do not change their
existing experimental/preview statuses.

## Proposed dependency tree, from SmartVektor downward

An edge means the parent uses the child's API. Repeated names refer to the same
independently shipped component, not duplicate implementations.

```text
contour                                 NEW, media: contour policy and presets
|-- parametric-eq                        NEW, media: arbitrary configured bands
|   |-- filter-design                    NEW, media: coefficients from parameters
|   |   |-- signal-filter                NEW, media: coefficient/state contracts
|   |   `-- fmath                        EXISTING, core
|   |       `-- wide                     EXISTING, core
|   |-- signal-filter                    NEW, media: sample/block execution
|   |-- audio-control                    NEW, media: gain/ramp/transition controls
|   |   `-- fmath                        EXISTING
|   |-- audio                            NEW, media: nonowning sample/frame views
|   `-- workspace                        NEW, core: checked layout and binding
|-- audio-process                        NEW, media: audio-domain adaptation
|   |-- audio                            SAME component
|   `-- stream-filter                    NEW, core: generic protocol + serial runner
|       `-- workspace                    SAME component
`-- audio-control                        SAME component
```

These are nine proposed new shippable components, counting SmartVektor itself.
Each has a real independent consumer/use case below. Related operations belong
inside their component: do not create a package for every multiply, ramp shape,
filter type or descriptor field. Generic math additions belong in `fmath` (or
another justified math component), never in the SmartVektor preset code.

### 1. `contour`: enhancement policy, not DSP primitives

Owns the ZO-inspired contour family, preset definitions, normalized strength
mapping, named macro controls and the composition of selected processing stages.
The freely configurable parameter set need not be restricted to EQ bands. No
hard-coded 32-step quantization. It exposes aggregate memory/window requirements
through lower-level contracts. Generic EQ filtering never depends on SmartVektor;
the EQ's built-in bass/treble configuration is described below.

The reference circuit derivation belongs in research first. Any reusable runtime
linear-system mathematics it requires must be extracted as described below; only
the particular circuit topology and its component-to-parameter mapping belong here.

### 2. `parametric-eq`: independently useful equalizer

Owns an arbitrary configured sequence of bands, band parameter validation,
coefficient preparation, channel state and changes between configurations.
Candidate band types are bell, shelves, high/low pass, notch and allpass, selected
independently. It reports capacity-dependent storage and supports float32 I/O.

Owner clarification, 2026-12-10: the EQ includes a built-in default configuration
with two ZO-style controls, bass and treble. Users can use this configuration
directly or supply one with other controls and any configured number of stages.
Two controls do not prescribe two sections. Exact curves, initial values and
mapping are still open; this requirement does not establish exact ZO emulation.
Hardware audit HZ-01: original ZO/ZO2 had bass contour plus product-specific
gain/volume behavior; the ZO FS documents independent bass and treble. Preserve
the requested two-tone software default as an extension and retain distinct
revision-specific reference configurations. See the [hardware investigation](smartvektor-hardware.md).
Keep default configuration data and mapping separate from the generic kernels,
without a reverse dependency on the SmartVektor composition. Do not duplicate
the default in multiple components; settle shared configuration ownership in the
architecture record. No automatic loudness or device drivers are implied.

Parameters remain in physical units where meaningful (Hz, dB, Q or shelf slope).
Q, bandwidth and shelf slope have different definitions; do not conflate them.
The [W3C Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/) gives the
biquad families and parameter conventions, including frequency-warping adjustments.
Use its equations as research references and implement from scratch.

### 3. `filter-design`: pure coefficient preparation and analysis

Owns first/second-order designs, normalization/sign conventions, frequency-response
evaluation and stable-domain validation. Keep design work separate from execution:
an embedded consumer can precompute coefficients and use only `signal-filter`.
Initial scope should be analytic first/second-order designs, with optional bilinear
mapping of first/second-order analog prototypes. No mandatory general polynomial
root finder or runtime circuit solver.

Recursion ends at arithmetic and existing `fmath`: trig for normalized frequency,
`exp`/`pow` for dB gain and `sqrt` for shelf formulas. Prefer Q/slope formulations
initially; octave-bandwidth formulas may justify `sinh` in `fmath`. A TPT branch may
justify `tan`; neither missing function must be built merely to accept float32
samples. Any substitute formula needs its own endpoint error analysis.

The [bilinear transform](https://www.dsprelated.com/freebooks/pasp/Digitization_Lumped_Models.html)
preserves analog stability but warps frequency. Prewarping can preserve a selected
frequency; it does not preserve every feature of a multi-resonance analog response.
This matters when evaluating a circuit-derived SmartVektor reference.

ZD-02 in the [digitization audit](../../plan/reviews/2026-12-11-zo-digitization.md)
separates two acceptance tests: algebra against the warped analog reference, and
fidelity against analog behavior at the same physical Hz. Define magnitude/phase
error budgets across rates and controls, including in-band features near Nyquist.
Prewarping one feature is not acceptance for the whole coupled response surface.

### 4. `signal-filter`: generic stateful filtering kernels

Owns first-order and second-order section execution, cascades, explicit coefficient
convention and state reset/continuation. Kernels accept samples or spans and know
nothing about Hz, knob labels, EQ presets or audio devices. An allpass uses the
same section machinery, not a separate mandatory phase-effect package.

Evaluate transposed direct form II as a compact reference realization, with
coefficient/state precision policies. Two state values per section/channel suffice
for that realization; coefficient storage can be shared across channels when the
configuration is shared. [CMSIS-DSP's documented layout](https://arm-software.github.io/CMSIS-DSP/main/group__BiquadCascadeDF2T.html)
is evidence for the state model, not code to copy. Low normalized frequencies,
high Q and many sections require numerical tests before selecting float state.

ZD-01 supplies a concrete precision counterexample: the hypothetical stable
sixth-order circuit becomes unstable when expanded coefficients are stored as
binary32 at several supported rates. Float32 I/O does not force binary32
coefficients/state. Compare SOS/state-space forms and precision policies; validate
the coefficients actually stored, including normalization, rather than only the
design's higher-precision prototype. Widening accumulation after coefficient
rounding is insufficient. Per-section scaling, internal peaks, residuals and
moving-control trajectories remain separate checks; six sampled rates and one
parts set do not validate the whole domain. Research polynomial/Routh helpers
are offline analysis, not mandatory runtime dependencies or shipped primitives.

Compare a TPT state-variable realization for moving controls where justified;
[Andrew Simper's derivation](https://www.cytomic.com/files/dsp/SvfLinearTrapOptimised2.pdf)
is a reference. TPT is a candidate realization, not proof that arbitrary rapid
modulation is stable or inaudible. Avoid committing to both realizations before
the comparison establishes a need.

### 5. `audio-control`: control trajectories and level arithmetic

Owns linear/logarithmic parameter ramps, explicit time-constant conventions,
amplitude/dB conversion and crossfade trajectories. Useful independently for
volume, panning, automation and smooth bypass. It does not choose the user's
preferred EQ curve or silently add compression.

Leaf operations: interpolation and counters, `exp`, `expm1`, `log` and `log1p` in
`fmath`. A one-pole time constant can use `exp(-1/(tau * sample_rate))`; use a
cancellation-aware form for very small changes. Specify whether a duration means
a time constant or arrival at a target. Parameter smoothing alone is not a safe
filter-state transition strategy. Compare parameter-domain designs with a
preprovisioned two-instance crossfade; the latter costs extra state and may have
phase cancellation, so it is not a universal solution.

### 6. `audio`: sample/frame representation

Owns nonowning float32 input/output views, frame/channel counts, sample-rate
description and explicit planar/interleaved/stride semantics for whichever layouts
are selected. No codec, resampler, sound server or implicit normalization/clipping.
Float32 representation does not guarantee values lie within [-1, 1]; the processing
contract must state accepted magnitudes and behavior for NaN/infinity.

This is independently usable by future audio sources, sinks, mixers and processors.
Use `std::span` and checked dimensions rather than duplicating `buffer` ownership.

### 7. `audio-process`: audio adaptation of the streaming contract

Owns frame/format/rate/time/control semantics for audio stages using the generic
protocol. It adapts requirements and latency through audio rate/time mappings.
It depends on `audio` and `stream-filter`; it does not own a second chain scheduler.

Arbitrary control counts and strict pay-for-use are compatible: the composition
selects stage capabilities; configuration supplies the number of those stages.
Any later heterogeneous erased adapter is a separate explicit cost.

For causal IIR-only configurations, propose one new frame as the minimum, zero
future lookahead, zero extra caller history and state retained in supplied memory.
This is zero buffering latency, not zero phase/group delay. Preferred batch size
is an optimization, not a correctness requirement. IIR response can have an
infinite mathematical tail; define an explicit finite drain bound or stopping
tolerance rather than claiming exact completion after a fixed number of frames.
Never allow the stream protocol to duplicate/drop input when a window advances.

### 7a. `stream-filter`: generic connectable streaming transformations

Owns the reusable query/prepare/bind/step/reset/drain protocol, consumed/produced
counts, input/output backpressure, bounded serial scheduling and caller-backed
edge/state/workspace planning. Generic over logical-item views, with no audio,
DSP math, allocator, OS, executor or coroutine dependency. Reusable for non-audio
transformations; the first real consumer is the EQ, not a synthetic-only demo.

The [detailed design](../../design/streaming-filters.md) specifies final-input
markers, short windows, tails, partial failure counts, finite liveness bounds,
in-place capability rules, rate-changing stages, event timing and the proposed
extension boundaries for runtime dispatch and split/join. This is a generic
processing contract, not an I/O abstraction replacing `async-io` ownership rules.

### 8. `workspace`: generic checked storage layout, without allocation

Owns size/alignment requirements, overflow-checked composition of layouts, and
binding validated subregions of a caller-owned byte span. Useful for all algorithms
with caller-provided scratch/state, not only audio. The same layout description
should drive both size calculation and binding, including object lifetime rules.

Leaf dependencies are `size_t`, `alignof`, spans, `expected`, checked multiplication
and addition. No provider, allocator callback, lease or free operation. The
processor uses deterministic offsets; the caller alone obtains backing memory.
Decide in an architecture record whether these facilities extend `core` or ship
as `workspace`; the proposal is the separate component to keep the dependency clear.

## Conditional branches below the same algorithm

These are not accepted features or implementation deferrals. They describe the
additional reusable components if a sound/model experiment demonstrates a need.

| Trigger | Independently shippable component | Recursive dependencies |
| --- | --- | --- |
| Exact linear circuit realization cannot be expressed by analytic sections | `linear-system` (core): discretization and state-space execution with caller-backed state | Existing `linalg`; add a pivoted general solve there if required. A TPT/trapezoidal algebraic loop must be solved, not given an arbitrary delay. |
| General transfer-function algebra/factorization is actually required | `polynomial` (core): bounded polynomial/rational operations; root solving is separate scope within it | Existing `fmath`; complex arithmetic only if the selected solver needs it. A standard complex type may suffice after freestanding verification. No generic root finder on the audio thread. |
| Measured/preferred harmonic texture | `waveshaper` (media): transfer curves, drive/bias/mix, optional antialiasing adapter | `audio-control`, `audio`, `workspace`; reusable curve math in `fmath` or `polynomial`, not SmartVektor. |
| Nonlinear processing needs oversampling | `resample` and `signal-fir` (media): fixed-ratio polyphase interpolation/decimation and FIR kernels | `audio`, `workspace`; coefficients from a separately scoped design path using `fmath`. No general asynchronous resampler required for initial fixed-ratio oversampling. |
| Genuine amplitude-dependent behavior or protection | `audio-dynamics` (media): peak/RMS detectors, attack/release, gain curves, channel linking | `audio-control`, `signal-filter`, `audio`; optional lookahead via a caller-backed delay-line facility. Detectors and gain computers remain independently usable modules of this component. |
| Explicit delay/lookahead or dry/wet alignment | `signal-delay` (media): caller-backed circular delay and optional fractional interpolation | `workspace`, arithmetic; interpolation scope driven by the actual use. Existing concurrent `sync` queues are not a DSP delay line. |

The [compressor tutorial by Giannoulis, Massberg and Reiss](https://aes.org/publications/elibrary/elibrary-page/?id=16354)
separates level detection, gain computation and smoothing. These are additional
mechanisms, not implied by frequency-dependent gain in the patent.

Nonlinear waveshaping introduces frequencies that can alias. The
[DAFx 2023 piecewise-polynomial waveshaper paper](https://dafx.de/paper-archive/2023/DAFx23_paper_61.pdf)
supports antiderivative antialiasing (ADAA) and its combination with oversampling.
ADAA needs near-equal-input handling, modifies the effective response and does
not automatically solve arbitrary nonlinear feedback. Select a method by measured
alias rejection, latency, CPU and sound; do not assume a plain `tanh` is sufficient.

## Build order and evidence

First establish an executable offline reference and a candidate contour mapping,
then build bottom-up. Proposed order:

1. `workspace` and `audio`, specifying their contracts with small independent examples.
2. `stream-filter` contracts and bounded serial runner; numerical `signal-filter`
   and `audio-control` can then proceed independently, reusing existing `fmath`.
3. `filter-design`, including high-precision coefficient/response references.
4. `audio-process` and `parametric-eq`, with moving-window and reconfiguration tests.
5. `contour`, comparing its presets with the reference and listening target.
6. Only after an experiment justifies them, the relevant conditional components.

Per-component tests must prove its own behavior, not only a SmartVektor demo.
Owner requirement, 2026-12-10: noise/artifact characteristics must be understood
and controlled, retaining only the selected "more analogy" character. The
[plan's noise/character contract](../../plan/adhoc/smartvektor-patents.md#noise-artifacts-and-the-desired-more-analogy-character)
requires an inventory per primitive and composition, measurements, cause isolation,
owner listening references and explicit acceptance limits. A component cannot
claim sound-quality completion from a low total noise/distortion number alone.
Cleanup must be verified to preserve the chosen character. Its cause is not yet
known, and arbitrary noise injection is not part of the selected design.

Core evidence includes impulse/DC/sine response, stability and decay, zero/full
strength, many bands/channels, small cutoff-to-rate ratios, frequencies approaching
Nyquist, 10/192 kHz endpoints and nonstandard rates. Test filter transitions as
time-varying systems. Test invalid controls/sample values and long silence, with
an explicit subnormal policy that does not change the host's floating-point mode.

Require partition invariance for a fixed sample-indexed control timeline, no
allocations across the lifecycle, exact/short/misaligned storage, sizing overflow,
output/state canaries, short and final windows, reset/rebind and failed
reconfiguration. Float32 I/O may use double internal state if measurement warrants
the cost; quantify this instead of silently narrowing coefficients or intermediates.

Storage is bounded by configuration. For a shared-coefficient TDF-II cascade of N
sections and C channels, the kernel needs 5N coefficient scalars and 2NC state
scalars, before descriptors, alignment, transitions and optional scratch. This is
an illustrative kernel accounting, not the final public memory-size formula.

No FFT is required for the initial kernels or their frequency-response evaluator.
FFT/convolution, audio file formats, hardware capture/playback, automatic loudness,
speaker models and a general GUI are separate future uses, not hidden dependencies.
An offline Python/high-precision analysis tool can verify equations without adding
its dependencies to the shipped runtime.

Every new component follows the repository's `new-library` workflow: its own
CMake project, package/export, version, public API, README, CHANGELOG, standalone
example, tests and benchmark; registry/dependency/footprint gates; hosted sanitizers
and freestanding checks; mutation evidence and independent adversarial review
before an implementation claim. Sources inform a from-scratch implementation.
No source code or registry entry was created by this study. Follow-up decision
0045 records the streaming-framework design; no deployed streaming component is implemented.

The owner's subsequent best-available testing request is documented in the
[software verification report](smartvektor/software-verification.md). Private
time-domain/native contract models now exercise sampled numeric/storage/window
behavior. Their helpers are test-only, not hidden runtime primitives: deployment
still requires the separate components and independent release gates above.

The subsequent [code refactor](smartvektor/code-refactor.md) extracts the first
independently shippable piece: experimental `signal-filter` 0.1.0, with normalized
binary64 section coefficients/state, validation, evaluation and history mapping.
The tree above remains the broader component proposal; sample/block adapters and
generic streaming scheduling have not all become shipping libraries. The native
model now composes this kernel with separate test-only frame, stream and optional
crossfade policies. Conditioning remains an offline preparation experiment.

The owner's WAV/app extension now adds `audio-sample`, `wav`, `filter-design`,
`audio-process` and `contour`, each with independent packaging. The bounded
file example consumes these public components and exposes repeated peaking bands;
it no longer requires the private contract model to process audio. Scope, evidence
and remaining release checks are in [the WAV implementation report](smartvektor/wav-example.md).
The general graph scheduler and calibrated original-ZO character remain separate
plan items; neither follows from a working file path.

The next [beyond-patent study](smartvektor/beyond-patents.md) prioritizes comparison
renders, controlled texture, bass dynamics and perceptual control mapping. Its
recursive primitive list extends the conditional branches above; these remain
proposed components, with no new runtime implementation or preferred sound claimed.

The [Contour bass-dynamics integration study](contour/bass-dynamics.md) makes that
branch concrete: fixed band arithmetic, independent power/envelope and gain-curve
primitives, group-linked dynamics and a shared binary64 frame composition before
the existing strength mix. Its reference probes and storage/failure analysis
remain research evidence, not shipped implementations of those new primitives.
