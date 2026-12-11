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

The sample-rate units are awaiting clarification: literal 10-192 Hz versus
10-192 kHz. Preserve the request without silently converting its units.

## Scope

Develop the design incrementally in this document, starting from the patent
research and the owner's listening experience. The sound target is the original
ZO's visceral texture with reduced unwanted noise. Cleaner measurements alone
do not establish success against that target.

The immediate deliverable is a plan, not a DSP implementation or a new library.
Potential implementation work is listed below without claiming it is authorized
or complete. Keep owner requirements separate from assistant proposals and
unverified explanations of the sound.

Roadmap overlap: the existing `media` area is a possible home for portable audio
processing. No corresponding audio processing item was found in the roadmap.
Phase 15's optional multimedia hardware work is separate from this portable
processing design. This branch makes no roadmap or phase-file changes.

## Agreed requirements and observations

- Strength is a floating-point value in `[0.0, 1.0]`, without a fixed 32-step
  quantization. Precision and validation behavior remain to be specified.
- Processing is parametric and supports an extensible number of controls; the
  interface must not hard-code only bass and treble.
- "Any number of knobs" does not yet prescribe a number of EQ bands, a filter
  topology, dynamic allocation, or an unbounded real-time resource requirement.
- Audio input and output samples are float32. This does not fix internal
  arithmetic or coefficient precision; those remain design choices.
- Processing is incremental and must not require the entire stream, including
  any whole-track preprocessing pass. A processor must report its required
  input window/context and permit that window to advance along the stream.
- Support the full requested sample-rate interval, rather than only a fixed
  list of common rates. Numerical endpoints depend on the pending units answer.
- Preserve the distinction between hiss/noise and the musical texture the owner
  preferred. It is unverified whether the texture came from contour shape,
  nonlinear behavior, phase response, headphone interaction, or a combination.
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

## Work items

- [ ] Resolve the control model: global versus per-stage strength, extensible
      parameters versus bands, and strength endpoints. Evidence: concrete example
      configurations reviewed with the owner; no implementation yet.
- [ ] Define parameter contracts: physical versus normalized values, numeric types,
      finite/range validation, sample-rate limits, units and control scaling.
- [ ] Resolve sample-rate units with the owner, then specify support throughout
      that interval, coefficient generation and behavior near Nyquist. Float32
      samples are selected; internal precision and invalid-sample handling remain
      open. No sample-rate conversion requirement has been established.
- [ ] Specify the moving-window query and advance contract above. Evidence for a
      future implementation: partition-equivalence tests, minimal-window progress,
      startup/EOF/tail cases and bounded memory over long streams, including rate
      endpoints and nonstandard intermediate rates. All are currently untested.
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
- [ ] Specify headroom, output limits and any optional protection or loudness
      adaptation. These were assistant suggestions, not selected requirements.
- [ ] If implementation is requested, write the necessary architecture decisions,
      then agree the library/API scope, examples and meaningful validation. Apply
      `plan/rules.md`, library gates and independent review before calling a
      library implemented. No audio implementation or acoustic validation exists.

## Decisions

No numbered architecture decision has been written. Continuous normalized strength,
extensible parametric controls, float32 audio samples and incremental processing
with explicit moving-window requirements are owner requirements. Implementation
mechanisms above remain proposals until resolved in the session.

## Changes to shared rules

None. Only the ad-hoc plan index is extended.

## Open questions

Design topics to resolve incrementally; none blocks creation of this plan:

- Does strength apply to the whole preset, each stage, or both?
- Which controls and stage types should the first concrete example expose?
- Is the first target an original-ZO-inspired preset, a general audio-processing
  engine, or both? How closely must a preset reproduce the original device?
- Does the requested sample-rate interval mean 10-192 kHz or literally 10-192 Hz?
  Asked in the session; answer pending.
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
  of 10 Hz to 192 Hz means 10 kHz to 192 kHz; no units assumption made pending reply.
