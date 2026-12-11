# smartvektor-patents: parametric audio enhancement inspired by the DigiZoid ZO

- Status: active
- Started: 2026-12-10, from 1d40f19
- Branch: `research/smartvektor-patents`
- Worktree: `/tmp/vtr-smartvektor-patents`
- Plan/index key: `smartvektor-patents` (the final component of the branch name)

## Request

2026-12-10, the owner's words:

> create a worktree with git-cow and operate from there. Find and read the two
> SmartVektor patents from DigiZoid / Paul Berg.

On the desired sound:

> the first Zo's boost sounded better, like it gave the music a real visceral
> texture. the second Zo, although cleaner, sounded almost sterile.

The owner's second unit is a ZO 2.2 or 2.3; the exact revision is uncertain.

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

## Scope

Develop the design incrementally in this document, starting from the patent
research and the owner's listening experience. The sound target is the original
ZO's visceral texture with reduced unwanted noise. Cleaner measurements alone
do not establish success against that target.

The current deliverables are the living plan, researched recursive component
breakdown and a connectable streaming-filter design, not a DSP implementation or
a new library. Potential implementation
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
  useful revision-specific context; not measurements of the owner's units.

The patent circuit has not been simulated or measured here. Its unspecified
component values prevent treating an arbitrary reconstruction as an exact ZO clone.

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
decision [0044](../../design/decisions/0044-connectable-streaming-filters.md) propose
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
- A global strength could scale a complete preset; optional per-stage strengths
  could control individual contributions. The owner has requested continuous
  strength but has not selected this global/per-stage arrangement.
- Candidate strength mapping for bell/shelf gain:
  `effective_gain_db = global_strength * stage_strength * configured_gain_db`.
  This is a starting proposal, not a universal mapping for cutoff, Q, phase or
  nonlinear stages. It does not preserve every possible original ZO contour path.
- Candidate endpoint contract: zero strength is neutral and one reaches the
  configured effect. Define bypass, latency and state behavior explicitly before
  adopting it, particularly for high/low pass filters and nonlinear stages.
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

## Work items

- [x] Research the algorithm's recursive component dependencies and existing repo
      primitives. Evidence: `research/projects/smartvektor-components.md` records
      the proposed tree, boundaries, inspected APIs, primary sources and build order.
      This completes a documentation study only; no DSP behavior is implemented.
- [x] Design connectable streaming filters and document alternatives/costs.
      Evidence: `design/streaming-filters.md`, decision 0044 and source comparisons.
      Documentation only; no API has been compiled and no runtime claim is made.
- [ ] Implement and independently validate the generic streaming contract and
      bounded serial runner if implementation is requested. The design lists
      storage, partial-progress, backpressure, EOF/tail, count-changing and
      nonconforming-stage tests; all runtime behavior remains untested.
- [ ] Resolve the control model: global versus per-stage strength, extensible
      parameters versus bands, and strength endpoints. Evidence: concrete example
      configurations reviewed with the owner; no implementation yet.
- [ ] Define parameter contracts: physical versus normalized values, numeric types,
      finite/range validation, sample-rate limits, units and control scaling.
- [ ] Specify the built-in bass/treble default configuration: contour curves,
      initial values, continuous-strength mapping and sample-rate adaptation.
      Future evidence: default construction exposes the two controls and custom
      configurations can replace/extend them without changing the kernels. Untested.
- [ ] Specify support throughout 10,000-192,000 sample frames per second,
      coefficient generation and behavior near Nyquist. Float32
      samples are selected; internal precision and invalid-sample handling remain
      open. No sample-rate conversion requirement has been established.
- [ ] Specify the moving-window query and advance contract above. Evidence for a
      future implementation: partition-equivalence tests, minimal-window progress,
      startup/EOF/tail cases and bounded memory over long streams, including rate
      endpoints and nonstandard intermediate rates. All are currently untested.
- [ ] Specify caller-provided storage sizing, alignment, binding and lifetime
      contracts, including reconfiguration. Future evidence: allocation traps over
      every lifecycle operation, exact-size/undersized/misaligned buffers, checked
      sizing overflow, buffer canaries and repeated window advancement without
      growth. All are currently untested.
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
      operating ranges and unknowns. Untested: no audio processing exists yet.
- [ ] Identify and document the cause(s) of the owner's desired "more analogy"
      character through measured, matched-level comparisons and owner listening.
      Define target behavior and acceptance limits; no cause is established yet.
- [ ] Validate that only the selected character survives cleanup within the defined
      artifact limits, with regression measurements and listening references.
      Untested; characterization, thresholds and implementations are missing.
- [ ] Specify headroom, output limits and any optional protection or loudness
      adaptation. These were assistant suggestions, not selected requirements.
- [ ] If implementation is requested, write the necessary architecture decisions,
      then agree the library/API scope, examples and meaningful validation. Apply
      `plan/rules.md`, library gates and independent review before calling a
      library implemented. No audio implementation or acoustic validation exists.

## Decisions

Decision [0044](../../design/decisions/0044-connectable-streaming-filters.md) records
the proposed streaming-filter architecture and its alternatives/costs.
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

None. Only the ad-hoc plan index is extended.

## Open questions

Design topics to resolve incrementally; none blocks creation of this plan:

- Does strength apply to the whole preset, each stage, or both?
- The default exposes bass and treble. Which contour curves, initial values and
  stage types should implement those controls?
- Is the first target an original-ZO-inspired preset, a general audio-processing
  engine, or both? How closely must a preset reproduce the original device?
- Which channel layouts, internal arithmetic/coefficient precision and execution
  targets matter for the first implementation? Audio samples are float32.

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
  `stream-filter` component proposal, detailed design and decision 0044, keeping
  audio adaptation, kernels and I/O ownership separate. No runtime implementation.
