# Contour: parametric audio enhancement inspired by the DigiZoid ZO

- Status: merged (f7be1444)
- Open items: carried into [phase 13d](../phase-13d-audio.md) (2026-12-12), in the
  close-out's recommended order; the unchecked boxes below are kept as the record.
- Started: 2026-12-10, from 1d40f19
- Branch: `research/smartvektor-patents`
- Worktree: `/tmp/vtr-smartvektor-patents`, removed 2026-12-12 after the merge. Its
  untracked research scratch (patent and product PDFs, archived DigiZoid pages, review
  notes: `tmp/`, 11 MB) is kept outside the repository, on the owner's machine, in
  `~/.local/share/vtr/smartvektor-patents-scratch/`.
- Plan/index key: `smartvektor-patents` (the final component of the branch name)

The owner selected **Contour** (`contour`) as the engine name on 2026-12-11.
SmartVektor / DigiZoid ZO remain inspirations. Branch, plan and research filenames
retain their historical topic; earlier log entries and review reports use the
names current at their recorded revisions. The active API/package rename map is
[contour-rename.md](../../research/projects/smartvektor/contour-rename.md).

## Session close-out — 2026-12-12

The owner requests a session close-out with limitations/recommendations, followed
by rebasing this branch onto current local `main`. This concludes the session's
development work; the branch remains retained and unmerged for integration.
No release, push, merge, hardware-fidelity or overall production-ready approval
is implied. This assessment supersedes earlier future-tense summaries of what
had not yet shipped; dated research, reviews and logs remain historical records.

### Delivered and verified scope

- Research of both Paul Berg/DigiZoid SmartVektor patents, circuit/digital
  cross-checks and explicit evidence limits. The active engine is **Contour**;
  the patents and ZO are inspirations. Patent PDFs remain untracked scratch data.
- Eleven independently packaged portable components: `signal-filter`,
  `audio-sample`, `wav`, `filter-design`, `audio-process`, `contour`,
  `signal-envelope`, `gain-curve`, `audio-dynamics`, `audio-meter` and
  `audio-transition`. Contour supplies a hypothetical patent-inspired two-knob
  default, continuous strength and caller-extensible parametric sections.
- External float32 audio, binary64 processing, fractional and integer rates
  within 10–192 kHz, incremental processing with explicit requirements/progress,
  and queried caller-owned variable storage. Allocation instrumentation covers
  normal, failure, reconfiguration, transition and meter lifecycle operations.
- Optional sustained-bass reduction with onset relief and smooth controls;
  tracking bypass removes stale-history re-enable errors while preserving exact
  dry output. Caller-backed structural transitions preserve bank histories and
  nested failure causes. The native processing path has no lookahead.
- Reusable WAV decoding/encoding and integer/float sample conversion, plus a
  bounded-memory configurable WAV-to-WAV application with optional observation
  of pre-encoding peaks/DC/RMS. Headroom and integer clipping remain explicit.
- API review before implementation, independent adversarial review and repaired
  findings, retained self-reviews, numerical references, allocation/footprint
  checks, mutations, parser fuzzing, standalone gates and portable execution.
  The [artifact report](../../research/projects/contour/artifact-validation.md)
  records 732 primary and 594 supplemental settled cases, zero declared-budget
  violations, 36 retained converged reconstruction checks, 714 byte-identical
  unchanged-law comparisons and 18 zero-error tracked re-enable comparisons.
  Final restored GCC passes 89 native cases, 23 analyzer calibrations, CLI and
  83 parser corpus inputs; explicit fused-arithmetic probes pass 92 cases.
  Those results precede this requested rebase; post-rebase checks are recorded
  separately rather than assumed from the earlier results.

### Limitations and recommended order of further work

1. **Measure the practical bass use first.** The supplied preset uses a 120 Hz
   band, 20 ms fast detection, 5 ms relief rise and at most 3 dB reduction.
   The confirmed aliasing stress case uses a 4.9 kHz band at 10 kHz sampling,
   microsecond controls and 24 dB range. Significant folding is established in
   that corner; an audible problem with the ordinary bass preset is not
   established. Existing low-bass product-bin measurements do not establish a
   complete alias ceiling. Next compare the actual preset and faster punch
   settings against matched, converged references using kick-over-bass and
   broadband music-like material at common music rates.
2. **Resolve extreme-modulation alias control with a measured budget.** Keep the
   confirmed gap explicit across the accepted settings. Establish alias,
   passband, peak, ringing and timing limits before choosing a higher-rate
   dynamics path. Reusable FIR/polyphase interpolation/decimation and delay
   primitives would be separate components. Oversample the nonlinear detector,
   gain calculation and wet correction; preserve the intended band response.
   Expose queried storage, latency, startup/drain and control-event association;
   align dry/wet and transitioning banks. Select a factor from measurements,
   rather than assuming 2x/4x is sufficient or the offline 2048x reference is a
   runtime requirement. This is an open item, not an approved deferral.
3. **Obtain quiet-machine CPU baselines.** Gates/smoke do not establish processing
   capacity or real-time headroom. Shared timing guards refused at load 13.23,
   and finally 9.96 against a 1.00 limit. Measure active/tracking/frozen bypass,
   one/two-bank transitions and metering at rate/channel/stage extremes, then
   optimize measured bottlenecks. No throughput claim is made now.
4. **Keep the general streaming design separate from the shipped subset.** The
   current synchronous 1:1 frame processors and homogeneous serial composition
   are real implementations. An arbitrary graph scheduler, general rate/count
   conversion and latency-aware graph composition remain design work. A
   resampler would be the next concrete caller for those contracts; add the
   abstraction through reviewed callers rather than speculative machinery.
5. **Choose sound and physical targets explicitly.** The cause of the desired
   "more analogy" character and fidelity to any ZO revision remain unverified;
   component values are hypothetical. Matched-level listening should select
   intended coloration. Causal recovery cannot anticipate an onset arriving
   during existing reduction; faster relief changes modulation. Lookahead,
   limiting and normalization remain separately justified choices with explicit
   storage/latency and artifact costs. Finite sample/reconstruction measurements
   do not guarantee arbitrary downstream headroom or universal inaudibility.

Pre-rebase evidence is anchored at `48b15734`; archived renderer identities and
source snapshots stay historical when the branch commits are rewritten.
The rebase must retain newer `main` infrastructure and distinct decision-record
identities. Its resolved overlaps and verification outcome follow in the log.

Rebase integration: all 70 branch commits replay onto local `main` at
`1a8e16759b746c964e63768eb508877df33a7d69` (382 newer main commits). A local
backup, `backup/smartvektor-patents-pre-rebase-20261212`, retains the original
history including this close-out. Shared registries/documentation retain both
sets of additions; newer build/test tooling, instructions, areas, drivers and
platforms remain present. Audio/runtime, WAV application, model-test and artifact
tool source content matches the pre-rebase backup. Main's unrelated color README
changes are retained.

Four audio decision numbers conflicted with newer main decisions and are now
unique: former 0045 → 0082 (streaming filters), 0046 → 0083 (EQ profile),
0047 → 0084 (section/transition policy), and 0064 → 0085 (bass dynamics).
Audio decision links/citations and the index follow the new numbers; patent
paragraph numbers and main's security/TCP decisions retain their identities.
Pre-rebase evidence/commit hashes are historical and are not regenerated merely
because history changed. Post-rebase verification is pending below.

The rebased main includes a more accurate `fmath::log`; unchanged audio sources
alone therefore do not establish identical numerical output. Re-run native
references on current math and compare representative newly rendered artifacts
with their archived inputs/outputs. Append the specific freestanding image as a
QEMU-test build prerequisite through the branch's existing `build-target:`
support, preserving the `qemu` label and avoiding unrelated whole-tree builds.
The newer size advisory flags the hosted exporter's 237-line `run` function;
splitting preparation, rendering and serialization is a useful tool-maintenance
follow-up, independent of runtime DSP behavior.

Post-rebase verification on the first main snapshot (`1a8e1675`): all 118 native
audio cases pass independently under fresh GCC, optimized Clang and ASan/UBSan
presets. All three also pass 23 analyzer calibrations, real WAV CLI checks and
83 parser corpus replays. Six shared script-prerequisite unit tests, formatting
of all 79 changed source files, dependency checks and the RIFF/WAVE compliance
claim audit pass. The exporter's size advisory is a nonfailing maintenance note.
All four freestanding smoke images link and execute on QEMU. Initial UEFI
configuration attempts used pre-rebase caches without main's new throwaway-TLS
option; fresh preset caches apply that existing development-only setting and
both UEFI retries pass. Deployment credential requirements are preserved.

Twelve representative re-renders cover common low-bass settings, six rates,
near-Nyquist/fast controls, high Q and re-enable events. Exact inputs, float32
outputs and gain traces match the archived cases byte for byte. Maximum double
output difference is `1.1102230246251565e-16` with the improved upstream logarithm.
The preserved new renderer SHA-256 is
`ab02d200eb80caa91563c2500dc2607e93dbfe883a110e2e068f2f19815fa6c0`;
details live in `build/contour-artifacts/rebased-spot-checks/comparison.json` and
the `build/contour-rebase-*.log` files. These are representative post-rebase
checks, not a claim to have rerun all 1,326 earlier artifact records or their
36 reconstruction checks. Full original evidence remains tied to its renderers.

While verification ran, main gained two CI/documentation commits (`9165c5bd`,
`a8cdea13`). The second replay succeeds onto
`a8cdea13c8606992ea367bce2943e438b21de696`, including its new CI-tier instructions.
It changes CI/documentation only; audio, numerical, CMake, test and artifact-tool
source content matches the just-tested first rebase. All 72 branch commits are
retained before this final log update. Local main is an ancestor of the rebased
branch; the backup preserves the original history. No roadmap changes beyond
main's own commits are introduced. The scoped checks above do not claim an
entire-repository `outer` or `last-line` CI ledger is green.

## Request

Standing quality direction, 2026-12-12:

> i want work on this repo to always be of production grade quality.

This applies to experimental work too. Functional test/gate results do not close
missing artifact or lifecycle acceptance evidence. Intentional feature limits
must be distinguished from unfinished quality work; optional lookahead/protection
is not automatically required. The owner prioritizes actual quality over a
release-contract exercise.

2026-12-10, the owner's words:

> create a worktree with git-cow and operate from there. Find and read the two
> SmartVektor patents from DigiZoid / Paul Berg.

On the desired sound:

> the first Zo's boost sounded better, like it gave the music a real visceral
> texture. the second Zo, although cleaner, sounded almost sterile.

The preferred unit is the ZO2 2.3 that the owner measured in 2012; the sterile one is the
ZO3 ("the ZO2 is what was reviewed there. there is a ZO3, however, that was the sterile
version", 2026-12-25).

On the controls:

> rather than use 32 levels, i want a floating point 0.0 to 1.0 on the strength.
> i also want it to be parametric with any number of knobs rather than having
> just a bass and trebble knob.

On this document:

> build an ad-hoc plan document. we'll incrementally update it in this session.

On sample format and streaming:

> i want it to work for audio samples that are float32. it should not need the
> entire audio stream available in one go -- it must communicate how much window
> it needs, and then be able to move the window forward. i want it to work on
> music at any sample rate from 10Hz to 192Hz.

The owner clarified the units in the session: **10 kHz-192 kHz**, meaning
10,000-192,000 sample frames per second.

On storage:

> it should not perform any of its allocation. it should get its buffer from its
> caller, but it should tell its caller how much buffer it needs.

On the repository architecture and this research:

> this project is setup as an "everything all at once library" with
> claude-compatible agent infra. you must adapt to using it in this session.
> the way this project is built, any math or audio primitives you build would
> be separate shippable bits of the library -- smartvektor would depend on them.
> do some research on what components you'd build. start from the smartvektor
> algo, and work down recursively to list the components you'd build.

On the default EQ configuration:

> the project's eq would have a built-in default configuration that matches the
> Zo's two control knobs.

On noise and character:

> bake into the plan that noise characteristics must be well understood with
> only the desired noise surviving. the noise we want to survive is whatever
> is making it sound "more analogy" to use my characterization.

On connectable streaming filters:

> i'm interested in developing a sort of 'connectable streaming filters' concept
> into the library. a bit like sox? but in code. this should be the first component
> that does that. design for it as best you can.

On the active research goal:

> Research the task. Be adversarial. Find issues with it. Deep investigate the
> hardware to learn the actual design. Make sure the plan is really perfect for
> a software-implemented zo.

Treat design completeness as unproven until the reference, identification and
acceptance contracts below have evidence. Do not substitute a useful generic EQ
or streaming framework for the software-ZO sound target.

Owner direction after the reference-evidence audit:

> i want you to test as best you can without those things.

Continue software-only numerical and contract testing without requiring hardware,
captures or owner listening data. Keep those uncertainties separate from what
model/reference tests can verify; they are not a reason to stop this testing.

## Scope

Develop the design incrementally in this document, starting from the patent
research and the owner's listening experience. The sound target is the original
ZO's visceral texture with reduced unwanted noise. Cleaner measurements alone
do not establish success against that target.

The current deliverables are the living plan, researched recursive component
breakdown and a connectable streaming-filter design, not a DSP implementation or
a new library. The owner's subsequent testing direction also authorizes test-only
time-domain/caller-storage models and reference experiments, without treating
their private helpers as deployed math/audio primitives. Potential implementation
work is listed below without claiming it is authorized or complete. Keep owner
requirements separate from assistant proposals and unverified explanations of
the sound.

Roadmap overlap: the existing `media` area is a possible home for portable audio
processing. No corresponding audio processing item was found in the roadmap.
Phase 15's optional multimedia hardware work is separate from this portable
processing design. This branch makes no roadmap or phase-file changes.

### Session working rules

Owner direction, 2026-12-10, retained here for subsequent session work: use this
repository's Claude-compatible infrastructure as the engineering workflow.
`CLAUDE.md`, `plan/rules.md`, `.claude/skills/new-library/SKILL.md` and the accepted
architecture decisions apply alongside the host agent's tool/instruction rules.
Use the available equivalent file-edit tools and `tools/check.py` entry points;
do not assume Claude-specific tool names exist in this host.

Math/audio primitives are independently shippable library components that
SmartVektor depends on. Reuse/extend existing primitives where appropriate; do
not hide new generic DSP/math under the enhancement algorithm. Each component
must build/test/package on its own and obey pay-for-use, freestanding, ownership
and allocation constraints. Component proposals are not accepted architecture
decisions; implementation gates apply when implementation begins.

## Agreed requirements and observations

- Strength is a floating-point value in `[0.0, 1.0]`, without a fixed 32-step
  quantization. Precision and validation behavior remain to be specified.
- Processing is parametric and supports an extensible number of controls; the
  interface must not hard-code only bass and treble.
- The EQ ships with a built-in default configuration exposing the ZO-style two
  controls: bass and treble. This is the default use of the configurable engine,
  not a restriction on custom configurations. The exact contour curves, initial
  strengths and internal stage count remain to be specified; two knobs do not
  necessarily mean two filter sections or establish exact hardware emulation.
  Hardware audit HZ-01 distinguishes this requested software extension from the
  original/ZO2 bass-only contour and the later ZO FS bass/treble controls. Retain
  revision/profile-specific reference configurations; do not change the owner's
  software default merely to copy an older control layout.
- "Any number of knobs" does not yet prescribe a number of EQ bands, a filter
  topology or an unbounded real-time resource requirement. Storage is supplied
  by the caller as specified below.
- Audio input and output samples are float32. This does not fix internal
  arithmetic or coefficient precision; those remain design choices.
- Processing is incremental and must not require the entire stream, including
  any whole-track preprocessing pass. A processor must report its required
  input window/context and permit that window to advance along the stream.
- Develop reusable connectable streaming filters, similar in purpose to SoX
  effects chains but composed in code. This EQ/ZO-inspired enhancement is the
  first real consumer; generic streaming infrastructure must ship independently.
- Support the full requested sample-rate interval, rather than only a fixed
  list of common rates: 10,000-192,000 sample frames per second, inclusive.
- The processor performs no dynamic allocation, including during requirements
  queries, initialization, coefficient preparation, processing, parameter changes,
  reset, draining or teardown. It reports its storage requirements, and the caller
  provides the backing memory. Passing an allocator callback to the processor
  does not satisfy this requirement; allocation remains the caller's operation.
- Preserve the distinction between hiss/noise and the musical texture the owner
  preferred. It is unverified whether the texture came from contour shape,
  nonlinear behavior, phase response, headphone interaction, or a combination.
- Noise and artifact characteristics must be understood, measured and controlled.
  Preserve only the contribution that produces the owner's desired "more analogy"
  character; unwanted noise/artifacts must be removed or kept within explicit
  acceptance limits. A lower aggregate distortion/noise number alone is not success.
- The ZO2 family's audio processing was analog with digital control. The reported
  generational difference is not evidence of an analog-to-digital audio transition.

## Research baseline

See [patent reading notes](../../research/projects/digizoid-smartvektor.md).

- [US20090290728A1](https://patents.google.com/patent/US20090290728A1/en): published
  application, component-level analog filter with digitally selected resistance.
- [US8787598B2](https://patents.google.com/patent/US8787598B2/en): resulting grant,
  functional gain/feedback/phase/damping description. These are two publications
  of one US application, not two separate granted inventions.
- [ZO2 review](https://www.audioholics.com/amplifier-reviews/digizoid-zo2): analog
  audio path with digital controls.
- [Generational comparison](https://newatlas.com/digizoid-zo2-personal-subwoofer-review/22320/):
  revised amplifier circuitry and contour settings. Equal indicator colors are
  not an established match of transfer functions between generations.
- [ZO 2.3 review and measurements](https://int64.org/2012/01/27/the-digizoid-zo/):
  revision-specific context with 75 ohm Xonar D2 loopback, 24-bit/48 kHz. Author
  identity and availability of original data have been asked in the session;
  whether this is the owner's review is not assumed.

The [hardware investigation](../../research/projects/smartvektor-hardware.md)
records manuals, plots, source conflicts and missing production-circuit facts.
The [archived primary-source ledger](../../research/projects/smartvektor/archive-sources.md)
records effective capture dates and PDF hashes. Original aggregate specifications
are recovered, but do not supply calibrated spectra, captures or a BOM. The
original guide confirms uneven 32-step contours; its scanning "continuous" mode
is not the requested continuous software parameter. Manufacturer graph families
are qualitative technology illustrations, not measured original-ZO treble data.
The research-only [ideal-circuit reference](../../research/projects/smartvektor/ideal_circuit.py)
cross-checks two loaded Figure 3 expressions against independent node equations:
1,400 response points, 2,800 comparisons, worst relative discrepancy 2.65e-13,
plus fixed-setting stability, asymptotic and loading checks. All four research
tests pass. The ideal topology is generically sixth order before cancellations;
positive-component fixed-setting stability does not establish safe knob movement.
All parts values are hypothetical. No actual product
has been measured/simulated with a verified BOM here. Paragraph 0038 and Figure 3
disagree about the A1/C1 connection; the reference explicitly follows the figure.

The source-input limit reports also conflict: high gain is given as 1.47 Vpp
(about 0.520 Vrms sine) in one report and 0.250 Vrms in another. They cannot
calibrate a nonlinear software model without mode/frequency/load/criterion data.
Original specifications likewise disagree or omit amplitude convention: bare
2.0 V maximum versus 1.4 Vpp (0.5 Vrms). Aggregate dB(A) noise is not dBFS, and
power/current claims do not establish supply rails or a software saturation knee.

## Design candidates, not yet accepted

The [recursive component study](../../research/projects/smartvektor-components.md)
traces the algorithm to existing math and proposed reusable libraries. The current
proposal is nine new components: `smartvektor`, `parametric-eq`, `filter-design`,
`signal-filter`, `audio-control`, `audio`, `audio-process`, `stream-filter` and
`workspace`. Reuse
`fmath`/`wide`; use `linalg` if a circuit/state-space reference needs it. Conditional
branches cover nonlinear processing, dynamics, resampling/FIR, delay and additional
linear-system/polynomial math. API spellings and implementation choices remain
unsettled. The [streaming-filter design](../../design/streaming-filters.md) and
decision [0082](../../design/decisions/0082-connectable-streaming-filters.md) propose
a typed synchronous core, bounded serial runner and separate audio adapter.

`stream-filter` owns the generic progress/window protocol and serial scheduling;
`audio-process` supplies audio formats, frame/time semantics and controls without
duplicating that scheduler. Stateful DSP kernels remain separate from both.

The patent circuit reference and an independently tunable parametric EQ are not
assumed equivalent. Derive the interacting closed-loop circuit before discretizing
it; an arbitrary delay between patent blocks would change its behavior.

- Compose an arbitrary collection of parametric processing stages. EQ bands are
  one stage type; allow additional controls without forcing every effect into EQ.
- Describe controls with names, units, ranges, defaults and scaling. Separate the
  processing engine from a UI that renders knobs or exposes selected preset macros.
- Candidate EQ parameters: type, frequency, gain and Q. Candidate types: bell,
  low/high shelf and high/low pass. The supported set remains open.
- The [first EQ profile proposal](../../design/parametric-eq-profile.md) makes a
  concrete recommendation: per-control continuous strength, an explicit optional
  whole-preset macro, initially neutral bass/treble, and distinct live-state versus
  steady-neutral behavior. It also specifies proposed control validation, channel
  views, numerical reference precision, invalid-frame handling and EOF selection.
  These are assistant design choices for review, not additional agreed owner
  requirements, a recovered ZO response or validated implementation. A simple dB
  multiplier is not a universal contour/cutoff/Q/phase/nonlinearity mapping.
- Smooth live parameter changes and use logarithmic frequency control. Choose
  transition algorithms by stability and audible behavior, not simply coefficient
  interpolation.
- Keep saturation, compression, phase shaping and protection as separate candidate
  mechanisms. None is established as necessary to recreate the original texture.

### Moving-window contract to specify

The owner's requirement is explicit window requirements and forward progress;
the API spelling and buffering model are not yet selected. The contract needs:

- A query describing required past context, new input and future lookahead, plus
  the output that can be produced. Distinguish sample frames, scalar samples,
  retained filter state, algorithmic latency and any preferred block size.
- An advance operation or processing result identifying consumed input, produced
  output and which overlapping input must be retained for the next window.
- Defined startup, insufficient-input, short-block and end-of-stream behavior,
  including whether final context is padded and how any tail is drained.
- Explicit ownership of input/output windows and retained history. Buffer sizes
  and state storage must be bounded for a configured processor, independent of
  track duration. The bounds can depend on sample rate and configured stages.
- Equivalent output for the same input and parameter timeline when delivered in
  different valid window partitions, within an agreed numerical tolerance.
- Requirements that update predictably when sample rate or processing
  configuration changes, with a defined transition/reset contract.

A stateful causal filter may require no caller-supplied past samples or future
lookahead; its internal state still persists across advances. Do not require
lookahead or a fixed FFT window merely to satisfy the window API.

### Caller-provided storage contract

Required behavior; the concrete API and whether storage is one partitioned region
or several explicit regions remain to be designed:

- An allocation-free requirements query reports byte counts and alignment before
  the caller provisions memory. Account for all configuration-dependent retained
  state, coefficients, history/lookahead, transition state and temporary workspace.
  Distinguish these storage bytes from audio-window lengths in sample frames.
- Requirements depend explicitly on the configuration, sample rate, channels and
  any selected maximum processing block size. Expose those dependencies so the
  caller can provision once for its intended operating bounds.
- Initialization binds caller-owned storage without assuming ownership. Document
  its lifetime, exclusivity, aliasing rules and when it may be reused. Small fixed
  processor objects may themselves live in caller-owned storage; no hidden heap,
  lazy caches or fallback allocations are permitted.
- Validate configuration, size, alignment and size arithmetic before using memory.
  Insufficient or unsuitable storage must return a defined error without writing
  outside supplied regions or leaving a partially usable processor.
- Advancing the audio window reuses the supplied state and workspace. Storage use
  is independent of stream duration; no accumulation of the complete stream.
- Reconfiguration within provisioned capacity reuses that memory. If the new
  requirements exceed capacity, report them and require the caller to supply
  adequate storage; never grow, replace or free the backing memory internally.
- Specify reconfiguration failure behavior and state migration/reinitialization
  explicitly. No silent fallback to a reduced processing configuration.

## Noise, artifacts and the desired "more analogy" character

This is a required sound-quality outcome, not an optional polish step. The word
"noise" here includes the owner's broader perceptual description: the desired
effect might be signal-dependent coloration rather than random noise. Do not
assume its cause, add arbitrary hiss, or erase the character merely to improve a
single cleanliness metric.

- Establish a baseline and an artifact inventory for each primitive, stage and
  complete configuration. Separate input noise passed/amplified by processing,
  newly generated noise, harmonic/intermodulation products, aliasing, resonant
  decay/ringing, clipping, DC, control clicks and window-boundary artifacts.
- Characterize level, spectrum, time/decay behavior and dependence on input level,
  frequency, sample rate, control settings and channel layout. Include silence,
  low-level tones, multitone signals, impulses/bass bursts and representative music.
- Isolate candidate causes using matched-level listening comparisons and stage
  ablations, supported by measurements. Document what produces the desired
  character, its useful operating range and any interactions. Hardware-reference
  uncertainty remains explicit until actual reference data is available.
- Identify desired versus unwanted contributions with the owner. Treat unknown
  contributions as uncharacterized, not automatically desirable because they
  resemble a hardware imperfection. Random noise may be retained only if evidence
  establishes it as part of the desired sound and the owner selects it.
- Define measurable acceptance limits per artifact and configuration, together
  with listening references for the desired character. Thresholds remain to be
  established; do not claim mathematically zero noise or equate inaudibility with
  absence. Intentional resonance/nonlinearity needs a documented target range;
  instability, accidental clipping and aliasing are not character by default.
- Preserve the desired contribution deliberately and reproducibly while controlling
  the others at their source. Generic linear primitives must not add product
  coloration implicitly. Put reusable character/protection mechanisms in separate
  shippable components and select them explicitly in the EQ/SmartVektor composition.
- Require regression evidence that unwanted artifacts meet their limits and that
  cleanup preserves the chosen character. Include control changes, window advances,
  reset/drain, allowed rate extremes and combinations of stages. No implementation
  is sound-quality complete while this characterization and validation are missing.

This does not require a blanket denoiser, noise gate or a particular limiter. The
mechanisms must follow the identified artifacts and the owner's sound target.
Scope processor-added artifacts and amplified source artifacts separately. No
claim of removing arbitrary pre-existing noise/clipping or controlling unknown
downstream hardware follows from this requirement (HZ-06).

The characterization work must include these concrete failure cases:

| Mechanism | Evidence required before accepting its behavior |
| --- | --- |
| Resonance/ringing | Impulse and bass-burst decay, pole margins, DC rejection and state magnitude across rates/controls; distinguish selected contour decay from instability |
| Numeric residuals | Long silence and low-level decay after excitation, float32 I/O versus higher-precision reference, roundoff/limit cycles and explicit subnormal handling |
| Moving controls/bypass | Repeated and interrupted ramps, simultaneous knobs, state migration/warm-up and transient gain; stable fixed filters alone do not validate the time-varying system |
| Cascaded gain/overload | Internal state/interstage peaks, bounded accepted inputs and overload recovery; a frequency-response maximum alone is not an arbitrary-waveform peak bound |
| Output reconstruction | State whether an output claim bounds stored sample peaks, reconstructed peaks, or both; float32 does not impose a [-1,1] ceiling, and conversion protection must be explicitly selected |
| Optional nonlinear processing | Harmonics/IMD versus level and frequency, folded alias energy, antialias-filter ringing/latency and loudness-matched character retention |

The software does not inherit charging/RF noise, switch pops or supposed overload
protection merely by targeting the ZO. Recovered manufacturer guidance explicitly
acknowledges distortion and charging-source noise. Add protection only with a
declared sound/latency cost and evidence that it preserves the selected character.

## Fidelity gates, before freezing the ZO model

These gates are independent. Infrastructure success cannot stand in for sound
identity (SF-06). The initial software architecture may progress alongside the
reference work, but must not freeze a generic shelf/bell as the recovered algorithm.

| Gate | Evidence needed | Current evidence/gap |
| --- | --- | --- |
| F0: target provenance | Original/2.x/FS/profile, control settings, units, source and termination for every curve/data capture | Primary original specs/guides and 2.3 plots located; calibrated original captures and exact second revision missing |
| F1: circuit mathematics | Loaded closed-loop derivation cross-checked independently; assumptions and source inconsistencies recorded | Ideal sixth-order Figure 3 model/order/fixed-setting stability checked; production BOM/nonideal op-amp behavior missing |
| F2: digital equivalence | Complex-response/polarity/transient comparison to the chosen analog/measured reference over rate/control domains, with explicit tolerances | Private binary64 time models match 80-digit oracle on sampled cases; full-domain, deployed realization and owner fidelity limits remain open |
| F3: calibrated level/load behavior | Float units to input volts, gain/mode, supply and output load; level sweeps and recovery without per-capture normalization hiding dynamics | Calibration and original response data missing; published limits conflict |
| F4: desired character | Matched-level comparisons isolating contour, phase, nonlinear/level/load contributions; owner-selected references and operating range | Owner's perceptual target recorded; causal mechanism and listening references not established |
| F5: artifact control | Per-stage/configuration limits, residual/noise/alias/transient tests and proof cleanup preserves F4 | Private models test decay, low-level error, instability, limit cycles and overflow; perceptual limits/character preservation and deployed components remain open |
| F6: streaming correctness | Partition/control equivalence, truthful window/storage queries, bounded scheduling and EOF/ownership tests | Native private model tests caller storage/backpressure/final/failure cases; full generic runner, control/rate adapters and deployed APIs untested |
| F7: independent shipping | Per-component API/docs/examples/benchmarks/dependency/footprint/freestanding/sanitizer/review gates | Six experimental media components and the WAV composition exist; quiet performance baselines, calibrated profile and full graph runner remain open; see code-refactor and wav-example evidence |

Calibration is configuration data, not a hidden constant: record input volts per
digital peak unit, hardware gain/mode and load when claiming voltage-dependent
coloration (SF-05). Linear contour matching and calibrated nonlinear matching are
different experiments. Match the former before adding a saturator or compressor.

Default-control mapping needs a documented response surface `H(f; bass, treble)`
and phase/transient behavior, not only two dB gains. Control-dependent frequency,
width, low-end roll-off and overall level may be coupled. Distinguish true digital
bypass from the hardware's lowest non-flat contour; the zero-strength endpoint
policy is still to be resolved. Interpolating hardware wiper resistance, dB gain
or filter coefficients yields different paths and none is accepted by default.

Numeric accuracy and sample-rate handling need a contract before implementation:
frequency-response errors near deep nulls use absolute rather than meaningless
relative/dB errors; pole/stability and transient decay checks cover low normalized
cutoffs/high Q at 192 kHz. At 10 kHz, unrepresentable treble settings need an
explicit reject/adapt policy. Any oversampled internal kernels must support their
higher internal rate. State precision, smoothing, tails, headroom and output
ceiling remain explicit choices; a frequency-response gain maximum alone is not
a worst-case arbitrary-waveform peak bound.

The [digitization review](../reviews/2026-12-11-zo-digitization.md) makes two
previously general risks reproducible:

- ZD-01: expanding the hypothetical sixth-order model and storing its coefficients
  as binary32 produces unstable poles at 44.1/48/96/192 kHz. Preserve the exact
  Schur and independently checked inverse-bilinear/Routh counterexamples as
  acceptance cases. Compare sectioned/state-space realizations and coefficient,
  state and accumulator policies; validate the actually stored coefficients and
  internal magnitudes. Float32 sample I/O remains the requirement.
- ZD-02: a correct bilinear response at warped analog frequency is a different
  result from analog fidelity at the same Hz. Set both algebraic tolerances and
  physical-Hz magnitude/phase/transient budgets across the rate/control domain.
  Reject/adapt out-of-band settings explicitly, and also test in-band warping.
  Compare prewarping/fitting/optional oversampling with explicit memory, filter,
  latency and work costs before selecting a mechanism.

Preparation must reject nonfinite/unstable stored-coefficient configurations
before binding. A prepared live update is validated before publication, without
partially mutating the active configuration on rejection. An admitted transition
must also preserve its stated numeric bounds at intermediate settings; checking
only both endpoints is insufficient. Unexpected processing failures follow the
declared sticky-failure/progress contract. No limiter may hide instability, and
no blanket double-precision or SOS safety claim follows from these probes.

## Adversarial review disposition

Reports were committed before fixes:
[streaming design review](../reviews/2026-12-10-stream-filter-design.md) and
[hardware/fidelity audit](../reviews/2026-12-10-zo-hardware.md).

| Finding | Design response | Remaining evidence |
| --- | --- | --- |
| SF-01 | Atomic caller-backed tile commit, restricted total fused scratch-free path | Yield/failure tests against implementation |
| SF-02 | Control coverage watermark, late-event rejection, lookahead association, drain cancellation | Partition/event and rate-change tests |
| SF-03 | Explicit relocatable trivial-value profile and object lifetime rules | Compile-time/type/lifetime tests |
| SF-04 | Jointly sufficient demand pairs with final context, worst-state capacity and charged scans/copies | Scheduler liveness/capacity/budget tests |
| SF-05 / HZ-04 | F0/F3 calibration and conflicting input-limit evidence | Actual calibrated captures/conditions |
| SF-06 / HZ-02 | Named early offline loaded reference; separate F0-F7 gates | Digital realization and hardware/character comparisons |
| HZ-01 | Separate original/2.x/FS identity and software two-tone default | Original/second-unit revision evidence |
| HZ-03 | Figure-based loaded linear model; no assumed harmonics/delay/noise | Physical nonideal circuit identification |
| HZ-05 | Published 2.3 magnitude plots scoped to known 75 ohm setup | Raw phase/voltage/original-unit data |
| HZ-06 | Scope added/passed artifacts; no universal source denoising claim | F4/F5 measurements and owner selection |
| ZD-01 | Stored-coefficient stability, realization/precision comparison and atomic rejected updates | Full-domain SOS/state-space, state/accumulator and transition evidence |
| ZD-02 | Separate exact-transform and same-Hz fidelity/error budgets | Selected mapping, tolerances, time-domain/transient/rate evidence |
| EQ-01 / EQ-02 | Scope 1:1 to real input; built-in remains preparable across all supported rates | Drain counts and selected rate-dependent surface validated in implementation |
| EQ-03 / EQ-04 | Distinguish local/external progress; checked float32 conversion with caller-backed frame staging | Buffered failure, per-channel overflow and untouched-output tests |

Independent re-review found SF-01 through SF-04 addressed at specification level;
runtime guarantees are untested. Another independent pass checked the circuit
transcription and mathematical cross-check. It caught a missed RMAA setup statement
and an undocumented level-alignment assumption; both were corrected. No report is
evidence of production hardware fidelity or a claim that this plan is perfect.

## Work items

- [ ] Follow through on the 2026-12-12 self-review under an API review before
      implementation: named workspaces/immutable geometry, independent control
      evaluation and onset-relief timing, smooth amount/punch updates, reusable
      two-stage composition, structured faults and thinner WAV orchestration.
      Caller contract, decisions and review: [API review](smartvektor-patents-api-review.md).
      Owner delegates implementation choices in this session; verification and
      independent review pass for the listed checks. Overall quality validation
      remains partial: the artifact investigation now covers a declared broad
      matrix/lifecycle surface, but extreme-modulation antialias control and
      quiet CPU baselines remain open. Timing is not the only quality gap.
      Evidence: `research/projects/contour/api-follow-through.md` and
      `research/projects/contour/artifact-validation.md`.
- [ ] Implement the owner-authorized bass dynamics change: independent envelope,
      gain-curve and linked dynamic-band components, optional binary64 wet-frame
      composition, WAV configuration/storage integration, meaningful numerical/
      artifact/streaming tests, mutations, fuzzing, gates and fresh review.
      Software is implemented under decision 0085: causal bounded sustain
      reduction with onset relief, retaining static defaults. Partial release
      status: quiet performance baselines and a measured extreme-modulation
      antialias-control gap remain outstanding; functional
      evidence is in `research/projects/contour/bass-dynamics-implementation.md`.
- [x] Analyze separating bass punch from sustained boom and its integration
      with Contour. See `research/projects/contour/bass-dynamics.md` and the
      retained standard-library probe. Quantify detector ripple, gain recovery
      and band-combination behavior; identify current fused-frame integration
      changes, independent primitives, caller storage and failure semantics.
      Analysis and production software verification are complete; listener
      preference remains untested.
- [ ] Evaluate the implemented feedforward dynamic band and onset relief through
      comparative listening against static cuts and sustain reduction without
      onset relief. Objective sweeps now cover 732 primary and 594 supplemental
      settled cases with independent references; see the artifact report.
      Positive attack boost/lookahead remain separate future experiments. Preserve
      current defaults and exact bypass; do not claim desired analog character
      from numerical tests alone.
- [ ] Resolve the artifact investigation's confirmed near-Nyquist/microsecond
      modulation aliasing without silently reducing the accepted parameter
      surface. Review a separate optional oversampled/modulation-bandlimited
      API, explicit latency/storage and measurable alias/passband budgets.
      Current characterization does not approve a deferral or classify the
      folded products as desired texture.
- [x] Rename the active engine/package, namespace, headers, build targets, WAV
      app and tests from SmartVektor to owner-selected Contour. Preserve patent
      provenance and historical research records; verify current usage, mutation
      recipes, independent packaging and integrations before committing the rename.
      Full Contour gate, three hosted integration profiles and independent review
      pass; source/config equivalence and all 36 mutation anchors are checked.
- [x] Research improvements beyond the patent reference against the implemented
      path; retain source links, component boundaries and a reproducible strength
      probe. See `research/projects/smartvektor/beyond-patents.md`. This completes
      the design study, not the proposed processing stages or a listening result.
- [ ] Build the next comparison/texture experiment described there: fixed-level
      WAV comparisons, independently packaged antialias/texture primitives,
      then separately evaluated bass dynamics. Validate artifacts and owner
      preference before selecting a new default; preserve existing core behavior.
- [ ] Evaluate profile-level strength mapping, digital response fitting and live
      transitions against the new study's explicit acceptance experiments. Keep
      optional playback-specific virtual bass distinct from original-ZO fidelity.

- [x] Resolve WAV-R1 from `plan/reviews/2026-12-11-wav-composition.md`:
      exact zero-strength bypass must skip wet arithmetic and retain finite dry
      output even when the valid wet path would overflow. Recorded before fix;
      regression, independent follow-up, all gates and bypass mutation pass.
- [x] Resolve WAV-R2/R3: phase-correct trailer remaining query and reachable
      trailer malformed-input unit/fuzz coverage. Recorded in the same review
      before fixes. Original repros, 2,160 retained trailer combinations, fuzz,
      independent follow-up, gates and trailer/duplicate-data mutations pass.
- [x] Resolve WAV-R4/R5 from the same committed review: reject doubled numeric
      signs and strengthen independent high-precision/channel payload checks.
      Corrected parser, exact independent CLI assertions, follow-up review and
      doubled-sign mutation pass.

- [ ] Owner extension: reusable WAV PCM/IEEE-float container support and sample
      conversion, followed by a bounded-memory WAV-to-WAV SmartVektor example
      with a small text configuration. Keep container, sample encoding, generic
      filter design, frame execution and patent-specific model independently
      shippable. Use caller-owned storage in libraries; file I/O/allocation in
      the hosted app. Include independent parser fuzzing, malformed input,
      conversion boundaries, partial I/O, end-to-end reference tests and review.
      Preserve float32 processing, continuous strength, arbitrary extra parametric
      bands and the bass/treble default. Default output float32 avoids automatic
      clipping; integer output clipping must be an explicit selected policy.
      Code is present in five separate portable components and the hosted
      `contour_wav` example; evidence is recorded in
      `research/projects/smartvektor/wav-example.md`. All five gates, three hosted
      profiles, real-file integration, independent review, fuzz campaigns and
      all 22 compile-valid mutations pass. Partial: required first quiet-machine
      performance baselines remain open; no production-ZO calibration is claimed.

- [x] Separate the section kernel from frame/stream mechanics: experimental
      independently packaged `signal-filter` plus separate test-only adapters.
      Eight kernel tests, 27 model cases and all new-component gate steps pass.
- [x] Replace indexed coefficients/state with named caller-owned value types.
      Independent long-double/80-digit recurrence, layout, constexpr and
      allocation-instrumented lifecycle tests pass; recurrence mutation killed.
- [x] Make coefficient replacement explicit: reset, history projection and
      optional caller-backed cold crossfade. Excited DC/cascade, analytic stereo
      endpoints, arbitrary windows/budgets/backpressure, busy/error/EOF/borrow
      tests pass; endpoint/projection/borrow mutations killed. RF-01/RF-02 fixed.
- [x] Evaluate section order/gain distribution against intermediate peaks and
      rounded error, preserving stored denominators/stability margins. Eighteen
      comparisons, 30 time-oracle cases and 216-section stability sweep pass.
      CB-01/CB-02/CB-03 fixed after committed independent reports; five boundary
      regressions pass and independent follow-up finds those findings resolved.
- [x] Return named errors with channel/section details and explicit lifecycle.
      Preparation, sticky failure, admitted/committed progress, resource/size/
      counter/overlap and reset/drain tests pass; sticky-error mutation killed.
- [ ] Finish the code-goal verification with the required quiet-machine first
      benchmark baseline. All 29 Python and 35 native cases pass; native suites
      pass GCC/optimized Clang/ASan+UBSan and FMA probes; all 14 mutations killed.
      Fixture regeneration, empty-call negative control, four freestanding link
      builds and four QEMU runtime probes pass. Component gate, standalone,
      release/dependency/footprint checks and explicit final format/tidy pass.
      Only quiet measurement remains pending; a 600-second lock wait refused at
      load 12.45 with other builds active (exit 75). After three consecutive
      blocked checks the goal is blocked solely on external host contention. Evidence:
      `research/projects/smartvektor/code-refactor.md`. This does not complete
      the broader calibrated EQ or generic graph-runner plan.
- [x] Complete the documented software-only time-domain/reference and native
      contract-model experiment suite requested by the owner. Evidence:
      `research/projects/smartvektor/software-verification.md`; 23 Python tests,
      16 native cases passing GCC/Clang/ASan+UBSan and FMA-enabled probe, 8 killed
      C++ mutations, fixture regeneration and empty-block negative control.
      AM-01/AM-02 corrected after review; explicit finite-grid/private-model scope,
      not completion of all future library, scheduler, control or acoustic gates.
- [x] Research the algorithm's recursive component dependencies and existing repo
      primitives. Evidence: `research/projects/smartvektor-components.md` records
      the proposed tree, boundaries, inspected APIs, primary sources and build order.
      This completes a documentation study only; no DSP behavior is implemented.
- [x] Design connectable streaming filters and document alternatives/costs.
      Evidence: `design/streaming-filters.md`, decision 0082 and source comparisons.
      Documentation only; no API has been compiled and no runtime claim is made.
- [x] Run independent adversarial design review and investigate primary hardware
      references. Evidence: the two committed reports and the hardware study;
      four research-reference tests pass. This is research/documentation progress,
      not completion of hardware identification or any runtime release gate.
- [ ] Resolve F0/F3 target identity/calibration and obtain traceable original-ZO
      behavior/BOM or calibrated reference captures. SF-05, HZ-01, HZ-04, HZ-05:
      evidence is currently incomplete, so exact hardware fidelity is unproven.
- [ ] Resolve F2/F4 with reference comparisons and owner listening before freezing
      the two-control default. SF-06, HZ-02, HZ-03: ideal topology alone is not a
      recovered production unit or established source of the desired character.
- [ ] Resolve ZD-01/ZD-02 from the digitization review: compare execution forms and
      precision using actually stored coefficients, choose same-Hz error budgets
      and mapping, and test transients/control movement. Six probe tests and five
      independent audit tests prove research counterexamples only, not a kernel.
- [ ] Validate the first EQ profile and EQ-01 through EQ-04 in implementation.
      The hypothetical Contour runtime has rate/control, numerical and streaming
      tests; hardware curve calibration, measured precision costs and owner sound
      selection remain unresolved. General profile/graph acceptance stays open.
- [ ] Prove revised SF-01 through SF-04 contracts against implementation; include
      the review's concrete counterexamples in the shared conformance suite.
- [ ] Implement and independently validate the generic streaming contract and
      bounded serial runner if implementation is requested. The design lists
      storage, partial-progress, backpressure, EOF/tail, count-changing and
      nonconforming-stage tests. Public 1:1 processors and homogeneous serial
      stages are tested; the general graph/count-changing runner is not shipped.
- [ ] Resolve the control model: global versus per-stage strength, extensible
      parameters versus bands, and strength endpoints. Evidence: concrete example
      configurations reviewed with the owner. Global strength, extensible EQ
      sections and selected amount/punch ramps exist; general per-graph control
      semantics remain design work.
- [ ] Define parameter contracts: physical versus normalized values, numeric types,
      finite/range validation, sample-rate limits, units and control scaling.
- [ ] Specify the built-in bass/treble default configuration: contour curves,
      initial values, continuous-strength mapping and sample-rate adaptation.
      Default two-control preparation and caller-added sections are tested;
      hardware-calibrated curves and perceptual strength mapping remain open.
- [ ] Specify support throughout 10,000-192,000 sample frames per second,
      coefficient generation and behavior near Nyquist. Float32 I/O, binary64
      internals, invalid-sample handling and fractional-rate preparation are
      implemented/tested for the current components. General rate-changing
      composition and the extreme-modulation alias-control gap remain open.
- [ ] Specify the moving-window query and advance contract above. Evidence for a
      future implementation: partition-equivalence tests, minimal-window progress,
      startup/EOF/tail cases and bounded memory over long streams, including rate
      endpoints and nonstandard intermediate rates. Current frame processors have
      these partition/progress tests; generalized graph/window conformance is open.
- [ ] Specify caller-provided storage sizing, alignment, binding and lifetime
      contracts, including reconfiguration. Future evidence: allocation traps over
      every lifecycle operation, exact-size/undersized/misaligned buffers, checked
      sizing overflow, buffer canaries and repeated window advancement without
      growth. Current typed-span APIs have allocation, sizing, overlap, canary
      and lifecycle tests; arbitrary raw-arena/general graph binding remains open.
- [ ] Define stage composition, ownership/storage and processing contracts, including
      channel layout, in-place buffers, state, sample-rate changes and real-time
      updates. Reconcile arbitrary configured counts with bounded processing cost.
- [ ] Establish a reproducible contour baseline and evidence limits. Distinguish
      patent-inspired behavior from measured emulation of an actual product.
- [ ] Design listening and measurement comparisons: matched levels, representative
      loads, frequency/phase response, noise, harmonics versus level, bass bursts
      and overload recovery. Hardware measurements depend on later access; do not
      make obtaining hardware a prerequisite for the software design.
- [ ] Determine whether texture needs processing beyond linear filtering. Compare
      contour-only behavior first; add mechanisms only with supporting evidence.
- [ ] Characterize noise/artifacts per primitive and complete configuration using
      the inventory and measurements above. Record input versus added artifacts,
      operating ranges and unknowns. Deployed stationary/fade probes exist;
      the declared 732/594-case sweeps and independent reference checks pass.
      Full-surface antialias control and perceptual acceptance remain open; see
      [artifact and limitations plan](smartvektor-patents-artifact-plan.md).
- [ ] Identify and document the cause(s) of the owner's desired "more analogy"
      character through measured, matched-level comparisons and owner listening.
      Define target behavior and acceptance limits; no cause is established yet.
- [ ] Validate that only the selected character survives cleanup within the defined
      artifact limits, with regression measurements and listening references.
      Characterization and regression mechanisms exist for the declared matrix;
      preferred-character selection and perceptual thresholds remain unresolved.
- [ ] Specify headroom, output limits and any optional protection or loudness
      adaptation. Current float headroom, explicit integer clipping policies and
      optional metering are documented/tested. Automatic protection, loudness and
      graph-wide peak guarantees remain separately justified future choices.
- [ ] If implementation is requested, write the necessary architecture decisions,
      then agree the library/API scope, examples and meaningful validation. Apply
      `plan/rules.md`, library gates and independent review before calling a
      library implemented. Eleven experimental audio components now exist,
      including reusable structural transitions/metering, together with the WAV
      composition and separate contract/research models.
      Quiet performance baselines, full graph/profile acceptance and
      acoustic/owner-character validation remain open.

## Decisions

Decision [0082](../../design/decisions/0082-connectable-streaming-filters.md) records
the proposed streaming-filter architecture and its alternatives/costs.
Decision [0083](../../design/decisions/0083-parametric-eq-reference-profile.md)
records the first EQ profile's control, precision, domain and EOF alternatives.
Continuous normalized strength,
extensible parametric controls, float32 audio samples and incremental processing
with explicit moving-window requirements are owner requirements. No dynamic
allocation and queried storage requirements with caller-provided backing memory
are also owner requirements. Implementation mechanisms above remain proposals
until resolved in the session. A built-in ZO-style bass/treble default EQ
configuration is an owner requirement, alongside support for custom controls.
Understanding and controlling noise/artifacts while retaining only the selected
"more analogy" character is also an owner requirement; its mechanisms and
acceptance thresholds have not been selected.

## Changes to shared rules

Added the self-review document type at the owner's request. `plan/adhoc/README.md`
defines its companion-file naming, provenance and retrospective scope; `CLAUDE.md`
links that convention. Self-reviews do not replace independent adversarial review
or add a new release gate. The branch also extends the ad-hoc plan index.

The owner's 2026-12-12 production-grade direction is recorded in `CLAUDE.md`,
`plan/rules.md` and `.claude/skills/new-library/SKILL.md`: API/caller review and
acceptance criteria before implementation, application/domain/event validation,
and no experimental-label or test-count exemption. The DSP checklist explicitly
covers artifact/reference quality, bypass/re-enable, transitions and interactions.

## Self-review

[Author self-review](smartvektor-patents-self-review.md), recorded 2026-12-11 against
`ce5314a`, preserves the two requested responses about development approach and
code design. Its recommendations are recorded observations, not implemented
changes or accepted architecture decisions at that baseline. The owner's next
request authorizes their code implementation; current scope/evidence is in
`research/projects/smartvektor/code-refactor.md` and the work item above.

A dated 2026-12-12 addition against `2ecc433e` preserves the further Contour bass
dynamics retrospective: DSP/control limitations, code organization, and the
owner's clarification that the proposed early composition exercise is API review.
These later recommendations are observations until separately taken up as work.

## Open questions

Design topics to resolve incrementally; none blocks creation of this plan:

- Does the proposed per-control strength/explicit macro arrangement match the
  intended controls? A concrete starting profile now exists for review.
- The default exposes bass and treble. Which contour curves, initial values and
  stage types should implement those controls?
- The session asks for both the general processing engine and original-ZO-inspired
  character. Which original reference and fidelity limits should freeze the preset?
- Which channel layouts, internal arithmetic/coefficient precision and execution
  targets matter for the first implementation? Audio samples are float32.
- Is the int64.org review the owner's, and are original measurement files still
  available? Which original ZO, source, headphones and tracks formed the preferred
  experience, and is the original unit still available? Asked in the session.

### Research completion audit, 2026-12-11

Patent/source reading, recursive components, adversarial reports and concrete
streaming/EQ profile proposals are recorded. The full research goal remains
partial: actual production-circuit values/calibrated behavior and the cause of
the owner's selected character are unverified (F0/F3/F4/F5). The same reference
gap has remained across the source, digitization and EQ-profile passes. No known
recovered source supplies the missing identification data. Further synthetic
math or framework design cannot prove those hardware/listening facts.

Next evidence needed is a traceable original-ZO reference unit or calibrated
captures/measurement records, plus the source/headphones/settings and an owner
comparison identifying the wanted contribution. Its availability has been asked
in the session. A generic clean EQ or arbitrary saturation/noise recipe cannot
substitute for that evidence. Implementation gates remain future work under the
current research/design scope; they are not claimed complete by documentation.

## Log

- 2026-12-10: Created the git-cow worktree and research branch from 1d40f19. Read
  the US application and grant and recorded their relationship and technical
  differences in the research notes.
- 2026-12-10: Owner described preferring the noisy original ZO's visceral texture
  over a cleaner second unit, identified as ZO 2.2 or 2.3. Corrected the working
  assumption: digital controls do not imply a digital audio path. The cause of
  the preferred texture remains unverified.
- 2026-12-10: Owner requested floating-point strength from zero to one and
  parametric processing with any number of knobs. Recorded extensible controls
  as requirements; recorded the assistant's band/stage architecture and strength
  mappings as proposals.
- 2026-12-10: Created this living ad-hoc plan at the owner's request and registered
  it in the index. This is the document to update as the session resolves scope,
  controls, architecture and validation.
- 2026-12-10: Owner selected float32 audio samples and incremental processing that
  reports its window requirements and advances through a stream. Added contract
  topics and future validation work. Asked whether the written sample-rate range
  of 10 Hz to 192 Hz means 10 kHz to 192 kHz.
- 2026-12-10: Owner confirmed 10 kHz-192 kHz. Recorded inclusive support for
  10,000-192,000 sample frames per second, including nonstandard intermediate rates.
- 2026-12-10: Owner required all buffer allocation to remain with the caller, with
  the processor reporting how much storage it needs. Recorded an allocation-free
  lifecycle, sizing/alignment query, caller-owned backing memory, capacity-aware
  reconfiguration and future validation work.
- 2026-12-10: Owner directed use of the repository's Claude-compatible workflow and
  independently shippable math/audio primitives. Read `CLAUDE.md`, the new-library
  skill, layout/composition/naming decisions and existing component APIs. Recorded
  this standing direction above and researched a recursive component tree, reusable
  foundations, optional mechanisms and the evidence needed for each layer.
- 2026-12-10: Owner required a built-in EQ configuration matching the ZO-style
  bass/treble controls. Updated the component study: the EQ includes this default
  while retaining configurable controls and stage counts. Exact contours and
  default values remain open; no new hardware-equivalence claim is made.
- 2026-12-10: Owner required well-understood noise characteristics with only the
  desired "more analogy" contribution surviving. Made artifact characterization,
  cause isolation, explicit acceptance limits and character-preserving regression
  validation required work. No random-noise, saturation or resonance mechanism is
  assumed to explain the preference without evidence.
- 2026-12-10: Owner requested connectable streaming filters, like SoX in code, with
  this EQ as the first consumer. Researched flow/drain, backpressure, format/size
  negotiation and EOF behavior in SoX, GStreamer and FFmpeg. Added the generic
  `stream-filter` component proposal, detailed design and decision 0082, keeping
  audio adaptation, kernels and I/O ownership separate. No runtime implementation.
- 2026-12-10: Active goal asks for adversarial research and deep hardware
  investigation to make the software-ZO plan defensible. Independent reviewer
  identified SF-01 through SF-06, recorded before fixes. Added the hardware study,
  HZ-01 through HZ-06 and executable ideal-circuit cross-check. Kept missing
  original data/BOM/calibration explicit, corrected the 75 ohm measurement setup,
  revised streaming contracts and added independent F0-F7 fidelity/release gates.
- 2026-12-10: Recovered archived manufacturer specifications, product brief,
  original manual and ZO2 troubleshooting/tips. Recorded an independent source
  audit in the hardware review before updating the research conclusions.
- 2026-12-10: Added traceable archive sources, original nonuniform-control and
  artifact guidance, and a factored sixth-order ideal reference. Independent
  derivation/numeric checks agree; four research tests pass. Added concrete
  artifact failure cases and retained all hardware/calibration/listening gaps.
- 2026-12-10: Final independent source/math/specification review found no
  substantive accuracy issue in these updates. PDF hashes, four research tests,
  relative document links and diff whitespace checks pass. Clarified terminal
  window queries; no runtime or hardware-fidelity claim follows from these checks.
- 2026-12-11: Added a research-only exact-rational digitization probe and recorded
  ZD-01/ZD-02 in `plan/reviews/2026-12-11-zo-digitization.md` before design-response
  changes. Expanded binary32 coefficients destabilize a hypothetical stable ideal
  model at several supported rates; same-Hz frequency warping is a separate error.
  Carry both into F2/F5; no production hardware or runtime-library claim.
- 2026-12-11: Committed the numerical review/repros before changing the design.
  Added stored-coefficient/transition validation and separate physical-Hz fidelity
  requirements. The six-test probe and five-test independent audit agree; an
  expanded binary32 denominator is unsuitable for the demonstrated case. All
  hardware-reference, full-domain and time-domain validation gaps remain open.
- 2026-12-11: Further board-photo/component/schematic searches found no verifiable
  production circuit. Added `design/parametric-eq-profile.md` as a concrete
  control/audio/lifecycle proposal, preserving the original sound target and
  separating ordinary API choices from missing measured contour/character data.
- 2026-12-11: Fresh review of the EQ profile identified EQ-01 through EQ-04:
  tail counts, full-range default preparation, stage-local versus external failure
  counts, and float32 output conversion overflow. Recorded the report before
  specification fixes; all are design scenarios, not implemented runtime bugs.
- 2026-12-11: Addressed EQ-01 through EQ-04 at specification level and added
  decision 0083. The profile now requires full-range built-in preparation, correct
  local/external failure accounting and checked multichannel float32 conversion
  using reported scratch. No runtime, original curve or desired-character claim.
- 2026-12-11: Read-only comparison found `main` now uses 0044 for mDNS. Renumbered
  this branch's streaming and EQ proposals to 0082/0083, updating references and
  retaining a note in the historical review. No main-checkout or roadmap edits.
- 2026-12-11: Independent follow-up found EQ-01 through EQ-04 addressed in the
  specification, with no new material contradiction. Audited goal completion:
  the original-unit/calibrated-reference and owner-character evidence gap still
  prevents verifying the full requested software-ZO plan; availability is pending.
- 2026-12-11: Owner directed best-available testing without original hardware/data.
  Added test-only time-domain/SOS comparisons and a native caller-storage/streaming
  model. Fresh review committed AM-01/AM-02 before fixes: Clang optimizes away part
  of an allocation positive control; Python's empty-call assertion invokes no API.
  No model DSP defect was confirmed. Continue software verification independently
  of the remaining hardware/character uncertainty.
- 2026-12-11: Completed the scoped software-only experiment suite. Binary64 SOS
  models match the 80-digit time oracle within 4.01e-13 peak-normalized error over
  30 sampled cases; float32 I/O error is about 2.67e-8 relative RMS in the low-level
  cases. Found 22/216 binary32 sections fail strict stability and reproduced a
  separate subnormal-state limit cycle. These are numerical findings, not ZO noise.
- 2026-12-11: Fixed AM-01/AM-02 and strengthened many-section/in-place failure tests.
  All 23 Python tests and 16 native cases pass in the documented configurations;
  all eight C++ mutations are killed and the empty-block negative control detects
  its injected error. Independent follow-up found no new substantive issue or
  overclaim. Recorded exact commands/results and remaining scope in the software
  verification report. Hardware uncertainty is not a blocker for these tests.
- 2026-12-11: Owner requested the previous two retrospective responses as a
  self-review, a new repository document type. Preserved both responses and their
  questions in `smartvektor-patents-self-review.md`, linked it here and documented
  the companion-file convention in the ad-hoc README and `CLAUDE.md`.
- 2026-12-11: Owner set a new goal: "change the things you want to change in the
  code." This authorizes all five code-design changes in the self-review. Work
  starts with the standalone `signal-filter` primitive and layered verification
  adapters; transition and section-order/scaling changes require executable
  comparisons and excited-signal regression tests, not just API renaming.
- 2026-12-11: Extracted the normalized section kernel and separated verification
  frame/stream policies with named types, error details and optional cold-bank
  crossfades. GCC five kernel/24 model cases pass. Independent review found no
  confirmed arithmetic/memory defect; RF-01/RF-02 identify borrowed-table
  ownership/EOF policy gaps and RF-03 stale transition wording. Recorded the report
  before changes; all new-component gates and remaining goal work stay open.
- 2026-12-11: Follow-up review confirmed CB-01/CB-02 in the offline conditioning
  search: overflowing candidates abort and NaNs can be hidden by peak reduction.
  Recorded `plan/reviews/2026-12-11-conditioning-boundaries.md` before fixes;
  correction and boundary regressions are required by the active code goal.
- 2026-12-11: The same review confirmed CB-03: nonzero subnormal power-of-two
  scaling can round and change a transfer coefficient. Recorded before its fix;
  require exact representability as well as finite/nonzero scaled values.
- 2026-12-11: Implemented the five code changes and RF-01/RF-02 fixes, retaining
  separate kernel/frame/stream responsibilities and pay-for-use crossfades.
  Conditioned sections change 14/18 sampled layouts, best measured intermediate
  peak ratio 0.90689; the 80-digit time-oracle error is 3.74e-13. Corrected
  CB-01/CB-02/CB-03 with finite input/metric checks, overflow rejection and exact
  representability checks, including retained regression probes. Gate/mutation/
  quiet benchmark and final independent disposition remain open.
- 2026-12-11: Completion audit confirms all five code recommendations at
  `3d7c973d`, with independent RF/CB follow-up, 29 Python/35 native passing cases,
  14/14 killed mutations, exact fixture regeneration, FMA probes (fused
  instructions confirmed), full component gate and four QEMU architectures.
  Explicit final lint covers ten files (none reformatted) and six tidy units.
  Quiet benchmark collection is still waiting under the shared performance lock;
  required first performance numbers remain unclaimed, so the goal stays active.
- 2026-12-11: The bounded 600-second benchmark wait ended with exit 75:
  `machine not quiet: load 12.45 (max 1.00)` and active external CMake/Ninja/
  compiler/tidy processes. No benchmark executed and no ns/op baseline claimed.
  Machine: cory-ThinkPad-W541, Intel i7-4810MQ at 2.80 GHz, x86-64. Reproduce:
  `python3 tools/perf/lock.py run --wait 600 -- build/linux-clang/vtr/signal-filter/signal_filter_bench --cpu 0`.
  All code and verification results are committed; the required quiet-machine
  measurement is the only remaining code-goal item. No user action or new
  hardware is required; the external build load must subside.
- 2026-12-11: First continuation revalidated the unchanged committed worktree
  and the sole remaining benchmark item. A new 45-second bounded lock attempt
  also refused (exit 75), at load 15.34 with external builders/tidy active.
  No benchmark ran. This is the second consecutive goal turn encountering the
  same external quiet-machine blocker; the goal remains active pending a change
  in host load. No additional correctness test or code change is justified by
  this measurement-only failure.
- 2026-12-11: Second continuation confirmed the same blocker for the third
  consecutive goal turn: the performance lock is free, but current external
  builders/tidy are active and an immediate guarded attempt refuses at load
  14.62 (limit 1.00), exit 75. No benchmark ran; no own build or measurement
  remains running. The code and correctness/gate/review work is committed and
  verified, with only the required first quiet timing baseline missing. Marked
  the goal blocked pending lower host load. Resume the recorded guarded command
  when the machine is quiet, record its numbers/machine in the component README,
  then close the last verification item and complete the goal. No code rework,
  hardware capture or owner permission is needed for that remaining operation.
- 2026-12-11: Added the owner's WAV/conversion/file-app extension as five reusable
  media components plus a bounded text-configured example and its memory-I/O twin.
  The model uses the hypothetical patent topology, with continuous two-knob
  defaults/strength and arbitrary extra bands. GCC passes 25 new cases, 28 model
  cases, independent Python CLI decoding and three corpus replays. ASan/UBSan
  fuzz campaigns complete clean (1,692,177 executions total). Fixed independently
  recorded WAV-R1/R2 and expanded WAV-R3 coverage, retaining 2,160 trailer cases.
  Formal independent gates, mutation execution and final lint remain open;
  quiet-machine benchmark numbers remain unclaimed. Decision 0061 records scope.
- 2026-12-11: Audio-sample, WAV and audio-process gates pass. Filter-design's
  own tests pass all profiles, but its unchanged fmath dependency times out at
  120 s in an unoptimized standalone build; the same sweep takes 113 s in the
  next gate at host load about 49. Give only that fixed-work accuracy sweep a
  bounded 600 s test budget, preserving every case and numerical threshold,
  then rerun the failed gate. No production math or WAV acceptance is relaxed.
- 2026-12-11: The Python CLI test exposed check.py's unconditional whole-tree
  fallback for script tests: it started about 900 unrelated ASan build steps
  despite the app already being built. Stopped only that verified owned process
  tree, then added opt-in `build-target:<name>` CTest labels, preserving legacy
  fallback behavior. Six targeted driver tests pass, including a negative
  control that detects the old fallback. The app declares its sole generated
  prerequisite; rerun ASan validation through the corrected wrapper.
- 2026-12-11: Corrected-wrapper ASan validation passes all 56 native cases,
  the independent real-file CLI test and three corpus replays. Strengthened
  R4/R5 regressions with exact multichannel/PCM payload checks, arbitrary
  17-stage/band tests, excited allocation monitoring and bounded retry failure
  checks. Retained 22 mutation specifications for the final serialized run.
- 2026-12-11: Fresh read-only follow-up confirms R4/R5, named diagnostics,
  output cleanup and strengthened excited/many-band tests; no further material
  issues found. It also reads the complete opt-in check.py label change and
  six driver regressions, confirming safe target validation, preserved legacy
  fallback, mixed native/script prerequisites and path-boundary handling.
- 2026-12-11: All five new component gates pass. The final filter-design
  standalone suite finishes in 206.7 s with the unchanged fmath sweep and its
  bounded 600 s budget. Final format/tidy also passes; only three test files
  needed formatting. Started the 22 source mutations serially after all gate
  processes exited; restoration and updated FMA checks follow.
- 2026-12-11: All 22 retained compile-valid mutations are killed (21 in the
  first run plus a corrected 1/1 retry; an invalid compile is not a pass).
  Restored-source GCC passes all 56 cases, CLI and three replays. Updated FMA
  probes pass audio-process/smartvektor, but expose exact coefficient equality
  in the new many-band wiring test: retained probe `/tmp/wav-fma-coeff.cpp`
  measures one b0 difference, 0.99023 scaled double epsilons. Use a tight
  eight-epsilon coefficient comparison for this wiring check; independent
  filter-design accuracy bounds and production contraction policy stay intact.
  Rerun simulation profiles, FMA and the arbitrary-band mutation after this fix.
- 2026-12-11: Corrected wiring test passes all six simulation cases under GCC,
  optimized Clang, ASan and explicit FMA contraction. All 22 current FMA cases
  pass in total; the final probe contains fused instructions. Independent
  follow-up accepts the tightly bounded wiring assertion, and the missing-band
  mutant is killed again (1/1). Production source is restored; rebuilding the
  normal simulation binary is the final correctness step before quiet-load check.
- 2026-12-11: Final normal simulation rebuild passes all six cases after the
  last mutation restores production source. All source-mutating, compiler and
  test jobs have exited; no `.orig` files remain. Scoped compliance check and
  whitespace checks pass. An immediate guarded WAV benchmark attempt refuses
  at load 130.72 (limit 1.00), exit 75, with external CMake/Ninja active. No
  benchmark ran. The current WAV extension is functionally verified and usable;
  its only remaining release-check gap is first quiet performance baselines.
  Keep that gap explicit in the component READMEs and matrix; the broader
  calibration/desired-character/full-graph work remains separately open.
- 2026-12-11: Owner asks to improve beyond the patents. Reviewed the current
  linear preparation/blend code and primary EQ, nonlinear-antialiasing, virtual
  bass, SVF and loudness references. Recorded a prioritized experimental design
  and recursive reusable components in `beyond-patents.md`. Retained an analytic
  strength-response probe: 54,054 sampled cases, largest dip below both endpoints
  0.92287 dB in an extreme deep low-frequency cut. This is a mapping observation,
  not an audibility, hardware-fidelity or sound-improvement claim. Proposed
  texture/dynamics/control/protection stages remain unimplemented; no defaults
  or runtime code changed. New sound selection requires comparative listening.
- 2026-12-11: Owner requests a new source-code name because the evolving engine
  will exceed SmartVektor, retaining it as an inspiration, and selects Contour.
  Renamed the active package/namespace/header, examples and tests, including
  registry, CMake dependencies, fuzz/replay targets, CLI labels and mutation paths.
  Historical patent research and original self-review text retain their identity.
  Rename validation and independent review are in progress; DSP behavior is
  intended to remain identical in this naming-only change.
- 2026-12-12: Continued and completed rename validation. Contour passes the full
  component gate: GCC/Clang/ASan, 23 tidy translation units, four freestanding
  links, dependency/release checks and standalone configure/build/tests. All 56
  native cases, independent CLI and three fuzz replays pass each hosted profile;
  six tool tests pass. Independent review finds no remaining rename defect in
  `plan/reviews/2026-12-12-contour-rename.md`; it checks 16 full-file equivalences
  and all 36 mutation anchors/target declarations. The author's separate
  14-source/config normalization also finds no DSP/config differences.
  Fixed a renamed test's expected alphabetic target order. Initial ASan driver
  was intentionally stopped in its verified owned process tree after missing
  native executables made CTest omit commands and trigger a whole-tree build.
  Explicitly built audio targets, confirmed zero fallback cases, and reran the
  full targeted ASan suite successfully. Documented this prerequisite in tools
  guidance. SmartVektor attribution and historical research/self-review stay;
  current API, app, docs and recipes use Contour. Existing performance/calibration
  and future enhancement gaps remain separately open.
- 2026-12-12: Owner asks: "ok, now analyze the 'separate bass punch from
  sustained boom'. see how that would integrate with contour". Recorded a
  detailed optional post-EQ/pre-blend dynamic-band proposal, with fixed poles,
  power-based group linking, onset-relieved bounded sustain cuts and reusable
  frame/envelope/gain components. Retained a Python reference probe: 36,900
  frozen-gain cases show no bound violations for the chosen reference bases;
  a generic two-pole lowpass counterexample boosts +0.9691 dB during a nominal
  cut. A 5 ms power follower has 3.3708 dB detector ripple at 40 Hz; separate
  time-domain evaluation agrees within 2.34e-5 dB. A 15 ms dB recovery leaves
  -4.299 dB after 5 ms from an initial -6 dB, limiting causal attack preservation.
  These are synthetic reference observations, not production or listening
  results. Runtime code/defaults remain unchanged; no PDFs were added.
- 2026-12-12: Owner says "make this change". Implementing three reusable
  primitives and optional binary64 wet-frame composition under decision 0085,
  plus WAV controls/storage and deterministic simulation. Initial GCC run passes
  74 native cases, CLI and three replays, including the independent long-double
  dynamic pipeline and allocation watch. Added selected-storage and real-file
  controls/bypass cases; gates, artifacts, mutations, fuzz and fresh review remain
  open. Progress/evidence: `research/projects/contour/bass-dynamics-implementation.md`.
- 2026-12-12: Current integrated GCC run passes all 75 native cases, independent
  real-file CLI checks, three corpus replays and the new static-no-dynamics
  symbol footprint check. All fifteen dynamics controls have explicit parser
  value/unit assertions. Prepared/streaming dynamics remains allocation-free
  under the positive-control instrumentation. Full format completes; optimized
  build passes and 32-unit tidy is still running. Commit this coherent code
  slice with gates/review/mutation/artifact validation still explicitly open.
- 2026-12-12: Independent review recorded before disposition in
  `plan/reviews/2026-12-12-bass-dynamics.md`: BD-R1 documentation drift and
  BD-R2 the independently identified late-channel atomicity regression gap.
  No production defect confirmed. Commit the report before documentation fixes;
  strengthened late-channel test and mutation proof follow as a separate change.
- 2026-12-12: Corrected BD-R1 current API/test descriptions. BD-R2 now puts
  arithmetic overflow on channel one after a valid channel zero, asserts both
  output samples unchanged and names the failing channel. GCC six dynamics
  cases and the selected 1-TU tidy pass; mutation proof remains required.
- 2026-12-12: Bass dynamics software verification completes: 76 native cases on
  GCC/optimized Clang/ASan, CLI, three corpus replays and static-no-dynamics
  footprint pass. All six affected component gates and four actual QEMU runtime
  link probes pass. FMA probes pass 37 cases. Config fuzzing is clean over
  6,421,663 executions in 60 seconds. The actual-node stationary probe records
  bounded observed gain ripple plus measurable harmonic/IMD/DC products, with
  explicit limits on interpretation; no preferred sound or analog noise is claimed.
  Independent follow-up resolves BD-R1/BD-R2 and accepts the new alias and exact
  moving-window/state regressions. All 22 compile-valid mutations are killed
  (21 in the batch plus a corrected 1/1 retry; invalid compile not counted).
  Restored source again passes the full GCC suite, with no saved originals.
  After owned jobs exit, all three new quiet-baseline guards refuse at load
  15.03 (limit 1.00), external builds confirmed in other worktrees, exit 75.
  No timing is taken; the release item remains partial only for first quiet
  baselines. Code, config and software evidence are ready for listening trials;
  comparative preference, broader artifact sweeps and hardware character remain
  separate open work.
- 2026-12-12: At the owner's request, appended the four further retrospective
  exchanges to `smartvektor-patents-self-review.md`, with date and reviewed
  revision `2ecc433e`. Preserved the original self-review and distinguished code
  design/organization from development approach and pre-implementation API review.
  Recording these recommendations does not implement or accept them as new work.
- 2026-12-12: Owner authorizes behavioral and organization improvements, with
  implementation choices delegated, and asks the author to practice API review
  before implementation. Wrote `smartvektor-patents-api-review.md` with object
  roles/lifetimes, reset/update rules, a concrete two-stage caller and typed
  failure contract. Independent API review precedes runtime edits.
- 2026-12-12: Independent API review is committed in `debdc18e`, before runtime
  edits. Resolved API-R1 finite ramps/bypass ordering, API-R2 exclusive node
  lifecycle and reset targets, API-R3 typed bind faults/detail validity and
  API-R4 access-aware stage conflicts in the caller contract. Implementation
  now follows these decisions; compiled two-stage caller and tests come first.
- 2026-12-12: Compiled and ran the reviewed two-stage caller before migrating
  the app. Implemented named workspaces/separate geometry, a standalone power
  controller with independent sustain/relief timing, finite live amount/punch
  ramps, typed selected bind/process details and serial-stage conflict checks.
  Split WAV config/preparation/I/O/rendering and preserve application faults by
  value. Independent source review recorded CR-R1 in `07568de6` before its
  failing-first alias regression and fix. Hosted builds and expanded tests are
  in progress; see `research/projects/contour/api-follow-through.md`.
- 2026-12-12: API-reviewed implementation now passes 97 native cases under GCC
  and optimized Clang, plus the two-stage example, CLI, corpus replays and
  static-no-dynamics footprint. New boundary tests cover independent relief
  timing/state bounds, finite ramps and cross-access aliases. A retained layout
  probe verifies unchanged default object sizes (cascade/progress 104/48 bytes
  on x86-64), with selected error storage explicitly measured. ASan/FMA/fuzz,
  the final 77-TU tidy, component/freestanding gates and final independent
  follow-up are in progress. Commit the coherent implementation with those
  remaining checks explicitly open; source mutations wait until readers exit.
- 2026-12-12: Further API compatibility inspection identified CR-R2: inheriting
  an empty detail base preserves default progress size but breaks the original
  positional aggregate initializer. Independent source review records this
  before the fix; retain a compile-time positional/designated caller regression
  and use a direct-field no-detail specialization without new default storage.
- 2026-12-12: CR-R2 is reproduced by the retained legacy-initializer probe
  (compile failure), then fixed by specializing the base-only progress fields.
  The same probe compiles/runs, and positional/designated/layout assertions are
  now in the native audio-process test. Compatibility-test tidy passes. The main
  tidy reader was still in unrelated core TUs when these media-only edits were
  made; no reader was compiling the edited source. Recheck affected consumers
  and gates against this final interface before closing validation.
- 2026-12-12: Extended the existing freestanding runtime probe to execute two
  connected dynamic bands and a live target update, reusing a shared immutable
  plan with disjoint caller workspaces. The one-band path remains exercised too.
  Edited/formatted this root test while gates were in standalone component
  checks and the tidy reader was in unrelated media TUs; its next four link
  builds and final QEMU runs validate the actual serial composition.
- 2026-12-12: Made the freestanding test release its earlier static cascade
  before reusing frame/state storage for dynamic compositions, matching the
  reviewed exclusive-borrow contract. No DSP behavior changed; final Contour
  links/runtime checks exercise this corrected test lifecycle on all four profiles.
- 2026-12-12: All five affected component gates pass (core, gain-curve,
  audio-dynamics, audio-process, Contour), including standalone packages and four
  freestanding links. Full format/77-TU tidy passes; compatibility consumers pass
  all three hosted profiles. Retained stationary artifacts are unchanged at
  printed precision; a new actual-node live-amount probe characterizes six
  fade-down events and exact ramp completion without claiming audibility or
  universal alias/peak bounds. Final serial QEMU/mutation/restoration work remains.
- 2026-12-12: API-reviewed follow-through software verification completes. All
  97 native cases pass three hosted profiles, 43 FMA cases pass (affected
  compatibility consumers rerun), parser fuzzing is clean over 3,931,021
  executions/60 seconds, and all five package gates pass. Actual two-stage/live
  processing runs on four QEMU profiles. All 40 compile-valid mutations are
  killed with zero invalid/survived; restored-source GCC again passes 97 cases,
  CLI/example/footprint and 38/41/42 corpus replays. Compatibility/layout probes
  pass after restoration, and no saved originals remain. Independent review
  resolves CR-R1/CR-R2 with failing-first evidence and finds no remaining concrete
  source defect. Both stationary and live-amount artifacts are measured with
  explicit limits. Final guarded timing attempts refuse at load 19.32 (limit
  1.00), external tidy jobs confirmed in other worktrees, exit 75; no benchmark
  ran. Software is ready for use/listening trials; release status stays partial
  for quiet CPU baselines, with broader character/calibration work still open.
- 2026-12-12: Owner deprioritizes a release contract and asks for a plan of attack
  on artifacts and documented limits. Recorded a proposed measurement-first
  investigation: independent analyzer/references, state/event/parameter sweeps,
  explicit budgets and minimized worst cases; then stale-state re-enable,
  caller-backed structural transitions and metering/headroom. Optional protection,
  lookahead or oversampling follows demonstrated need. API review still precedes
  behavior changes. This is planning; no runtime code changed.
- 2026-12-12: Owner makes production-grade quality a standing repo requirement
  and asks why artifact/behavior work was left out. Author assessment: completion
  scope emphasized primitives, functional invariants and gates; narrow artifact
  probes were allowed to stand in for broad end-to-end acceptance, and initial
  freeze/reset policies carried forward without sufficient event characterization.
  Those were engineering/handoff choices, not missing infrastructure or an owner
  waiver. Recorded the standing direction in shared instructions/checklist and
  corrected current readiness wording: broad artifact/lifecycle validation is
  incomplete quality work alongside timing, not merely a release-policy issue.
  Limiter/lookahead remain candidate features whose necessity follows evidence.
- 2026-12-12: Owner authorizes execution of the artifact/limitations plan. Start
  with calibrated analyzer/exporter and a reproducible baseline; wrote the next
  API/acceptance contract before runtime edits. Review tracking bypass, caller-backed
  two-bank transitions and independent streaming metering, keeping additional
  protection/lookahead/oversampling conditional on measured need. No timing-load
  condition blocks sample-based artifact work.
- 2026-12-12: Added independent offline DFT/reconstruction calibration and a native
  deterministic artifact exporter, with pinned development-only NumPy/SciPy/
  Matplotlib dependencies (decision 0034). All seven analyzer calibration cases
  pass through check.py. Prototype re-enable search reproduces 18 stale-history
  errors, maximum 0.028643202 FS; corrected exporter ownership and unsigned
  threshold construction before collecting the authoritative baseline. Expanded
  cases include impulses, steps, sweeps, noise and above-unity complete chains.
  ART-API-R1..R6 contracts are now explicit; versioned budgets and full baseline
  remain pending (R7). No readiness claim follows from these intermediate results.
- 2026-12-12: Independent draft-code review records ART-RUN-R1 (root coefficient
  storage versus nested writable-stage conflicts) and ART-RUN-R2 (contradictory
  finite meter state) before fixes. Report:
  [artifact runtime](../reviews/2026-12-12-contour-artifact-runtime.md).
  Both require reproductions and failing-first regressions; component gates and
  artifact acceptance remain open.
- 2026-12-12: Clean baseline-v2 completes all 732 renders, with zero preparation/
  processing faults. Preserve its native executable and inputs. Freeze version-1
  engineering/reference/regression budgets before bypass tuning. Re-enable
  criterion is <=2e-6 FS against continuously tracked histories. The wider search
  reveals strong folded-product candidates in deliberately fast/full-band controls
  and nonsteady high-Q windows; neither is called transparent. Independent
  response-matched alias references and resulting mechanism decisions stay open.
- 2026-12-12: Runtime follow-through passes the 82 selected native cases plus
  real WAV CLI and both new compiled examples: tracking bypass (failing-first
  at four rates), independent caller-backed audio-meter, reusable audio-transition,
  selected double publication, recursive stage readiness/effective equivalence/
  rights-aware conflict queries, and opt-in WAV pre-encoding meter reports.
  ART-RUN-R1/R2 both have compile-valid failing-first regressions and now pass.
  Default float cascade layout/aggregate compatibility checks remain unchanged.
  Full candidate artifact matrix, profiles/gates, mutations, additional convergence
  references and fresh final review remain active work; this is not completion.
- 2026-12-12: Follow-up independent review records ART-RUN-R3 before fixes:
  serial-of-serial conflict validation lacks a composable detail query and the
  WAV adapter assumes a leaf cause. Resolve with recursive optional conflict
  detail and a selected typed render failure tree; no fixed nesting/path limit.
  Add true two-level/later-child collision and observer rejection coverage.
  First freestanding gate also catches a local name shadow in its new smoke
  composition; fix and rerun both link profiles after current readers finish.
- 2026-12-12: ART-RUN-R3 is reproduced with two compile failures (missing nested
  conflict-fault protocol; invalid nested-to-leaf WAV assignment), then repaired.
  True two-level serial/later-child collision/runtime path tests and selected
  typed render failure trees pass. Three new observer tests verify rejection
  before encoding/write and preserve malformed/corrupt/exhausted meter causes;
  real CLI still emits identical metered/unmetered WAV bytes. Rename the shadowed
  freestanding smoke variable and add the meter Ownership heading found by gates.
  Fresh gate reruns and independent verification remain pending.
- 2026-12-12: Independent analyzer review ART-AN-R1..R4 records four acceptance
  defects before fixes: incomplete matrix/calibration acceptance, unwired budget
  fields, missing Richardson doubling pairs, and peak validation without matching
  independent real context. Preserve rendered data/binaries, harden the checker,
  and rerun reports; earlier self-converged peak reports are intermediate evidence.
  R3 runtime fixes and observer failure tests have independent repaired disposition.
- 2026-12-12: The hardened primary checker validates all 732 cases, with zero
  measured violations: all 714 unchanged-law outputs match baseline bytes and
  all 18 tracked re-enable cases have zero float32 reference error. All 594
  periodic configurations now have longer pole/controller-informed renders.
  Both new library gates pass native/Clang/ASan, all four freestanding links,
  dependency/release/standalone checks. Remaining validation is still active.
  Analyzer follow-up records ART-AN-R5 before fixes: resumed output could be
  relabelled by a new renderer without content-bound provenance. Bind immutable
  directory identity and per-case ledger hashes before reuse; keep old first-run
  archives unchanged and ineligible for resume. Extend control fingerprints with
  an explicit versioned freeze/track interpretation for the legacy primary data.
- 2026-12-12: Repair ART-AN-R1..R5 with strict effective-control/matrix hashes,
  calibrated versioned acceptance, actual Richardson doubling pairs, independent
  same-interval/context peak refinement with finite-interpolant grid bounds, and
  immutable content-bound render checkpoints/child-retained directory leases.
  All 23 Python calibration/integrity tests pass; fresh source review finds no
  remaining named defect. Keep the original first-run settled archive immutable.
  A current schema-2 case-108 rerender matches all five archived data files exactly.
  Add double-bank cancellation-before-float32 and no-allocation transition/meter
  coverage. All 79 selected native cases pass in the FMA profile and ASan/UBSan;
  WAV CLI checks also pass under sanitizers. Updated smoke executes successfully
  on all four freestanding QEMU profiles. Two 60-second parser campaigns exercise
  5,231,679 config and 5,676,209 WAV inputs cleanly. Final reconstructed-peak
  reports, mutations, remaining optimized checks and quiet timing remain active.
- 2026-12-12: Complete the declared artifact report runs: 732 primary cases and
  594 supplemental settled cases have zero faults/declared-budget violations;
  all 24 primary / 12 supplemental retained reconstruction checks converge.
  All 714 unchanged-law outputs match baseline bytes, and all 18 re-enable
  reference errors are zero. Full reconstruction is scoped to retained cases,
  not every matrix window. Six affected component gates and all four QEMU
  executions pass; selected GCC/Clang/ASan/FMA suites and parser campaigns pass.
  Kill all 19 runtime/analyzer mutations, restore source byte-for-byte, then
  pass normal GCC again: 89 native cases, 23 Python calibrations, CLI and 83
  corpus inputs. Record repeatable specs and measured results in
  [artifact-validation.md](../../research/projects/contour/artifact-validation.md).
  Quiet timing guard refuses at load 13.23/limit 1.00. The confirmed extreme
  modulation alias-control gap remains an explicit open work item; this report
  is not a production-ready or preferred-texture claim.
- 2026-12-12: Clarify FMA evidence: the normal `linux-fma` profile selects the
  capable ISA while retaining contraction-off policy. Additionally pass 92
  current numerical/composition/allocation cases through Clang probes with
  explicit `-march=x86-64-v3 -ffp-contract=fast`. The first probe setup omitted
  the test-runner implementation and only failed to link; the corrected full
  run has zero failures. No runtime source change was needed. Final independent
  claims review supports the declared scope while retaining the open alias,
  owner-listening and quiet-timing limitations.
  A final full-benchmark guard retry also refuses at load 9.96 with other
  CMake/Ninja builders; no performance run occurs.
- 2026-12-12: merged as f7be1444 (tools/adhoc.py close).
