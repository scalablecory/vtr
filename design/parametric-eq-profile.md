# Proposed first parametric EQ profile

2026-12-11. A concrete starting proposal for the owner's review, not accepted
architecture, a recovered ZO preset or implemented code. The
[streaming contract](streaming-filters.md) governs composition/storage/lifecycle;
decision [0046](decisions/0046-parametric-eq-reference-profile.md) records policy
alternatives; the [living plan](../plan/adhoc/smartvektor-patents.md) governs sound identification.
This profile resolves ordinary API choices without inventing production curves.

## Controls and defaults

- The built-in configuration exposes exactly two controls named **bass** and
  **treble**. Each has a continuous normalized strength, initially zero. Arbitrary
  configured control counts use the same descriptor/value mechanism; there is no
  fixed 32-position table or maximum of two controls in the engine.
- Use binary64 control/design values in the first reference profile. Reject NaN,
  infinities and strength outside `[0,1]`; do not silently clamp. Float32 sample
  I/O remains independent of control/coefficient/state precision.
- Strength belongs to a control, not implicitly to every section. Its declared
  mapping may change several frequencies, gains, widths or other coefficients.
  Physical parameters such as Hz/dB/Q retain those units; they are not all called
  "strength" or forced into the same interpolation law. Q and shelf slope differ.
- Zero means the neutral endpoint of that **software control's** response path;
  one means its configured full endpoint. With every contribution neutral, the
  initial/reset EQ is unity, with independent channel state. Hardware minimum
  contour is a separate reference setting and must not be labeled unity.
- Do not impose a hidden master-strength multiplier. If a consumer needs a
  whole-preset control, configure it explicitly as a macro over that preset's
  response surface. Ordinary output volume is a separate gain stage. The built-in
  UI remains two controls; custom configurations can expose more.
- Control IDs are stable within the prepared configuration. Duplicate/unknown IDs
  and incompatible value units are errors. Runtime control/stage counts, pending
  events and transition storage are preparation bounds backed by caller memory.

Unity initialization is a software usability choice, not a claim that the preferred
ZO effect is neutral. The actual bass/treble response surfaces, full strengths and
mapping remain release blockers for this built-in sound configuration. A clearly
named hypothetical patent profile may serve research; do not ship its arbitrary
parts as an identified original-ZO default. Keep original/2.x/FS references distinct.

## Audio and numerical domain

Accept finite binary64 sample rates throughout `[10000,192000]` frames/second,
including nonstandard and fractional rates. Channel count is positive and fixed
for a prepared instance. Shared EQ controls apply equally to channels, with
separate filter state and no crossfeed/channel mixing. Reject a format change
until explicit reconfiguration; queued frames retain their original format.

The built-in two-control configuration must remain preparable across that whole
rate interval (EQ-02). Its documented response surface is allowed to depend on
sample rate; expose effective parameters and fidelity limits. Do not reject the
built-in 10 kHz configuration merely because a hardware treble feature exceeds
5 kHz, silently disable its control, or claim identical unavailable bandwidth.
Exact adaptation and corners remain part of the missing sound-surface work.
For custom physical-Hz requests the initial policy is strict rejection of an
unrepresentable setting; an explicit rate-relative control/mapping can instead
request adaptation. Do not silently relocate that custom request.

Provide explicit planar and interleaved float32 frame views. Layout adapters
validate extents/strides and forbidden overlap with checked arithmetic before
access; zero frames are valid and are not EOF without `final`. No implicit channel
or sample-rate conversion. The view/format choice must not duplicate scheduling.

The first **numerical reference** uses binary64 coefficients, state and arithmetic
to compare realizations; deployment precision remains subject to error/cost
evidence. Test SOS/state-space choices and actual stored coefficients under
ZD-01/ZD-02. No single expanded sixth-order binary32 default. A narrower selected
profile must meet the same declared sound/numeric limits and report its own
workspace; an unused precision alternative adds no runtime state/work.

The caller supplies a finite positive input-peak bound for the prepared numerical
domain. Float32 values above one are allowed within that bound. No implicit clipping,
normalization, dither or denoising. Reject a frame with nonfinite/out-of-domain
samples before admitting that frame to EQ state; return the valid preceding prefix
and follow the sticky-failure contract. Validate all channels of the frame before
mutation. This rejection is **EQ-stage-local** (EQ-03): upstream filters may have
already accepted external input into their own storage. Chain reports use actual
external progress, without rolling it back to the local EQ prefix or replaying
already accepted input. Internal overflow/numeric failure is also an error, with
actual committed counts, not a new sound effect. Generic chain admission must respect the selected
stage domains; a gain stage can require a larger downstream input bound.

Check final result finiteness and float32 finite-range representability **before**
narrowing and before committing an output frame (EQ-04). Validate every output
channel first, using reported caller-backed frame/tile scratch where necessary;
no channel-sized hidden stack array. On failure the input may already have been
accepted and state advanced. Report that actual input count and only prior valid
output frames; leave the uncommitted output suffix untouched and require recovery.
Do not silently return infinity or clamp. Transient and excited-state peaks also
belong to the numeric-domain checks; a frequency-response maximum is insufficient.

Linear EQ does not require a volts calibration. Any selected voltage-dependent
coloration requires explicit amplitude calibration and identified gain/load/supply
conditions. Do not infer volts from float32 or set a saturation knee from conflicting
manufacturer input limits.

## Streaming and changes

During real-input processing the causal-IIR reference consumes/produces equal frame
counts (EQ-01), needs one new frame
to make progress, has no lookahead/caller-supplied history, and retains bounded
per-section/channel state. This describes a candidate realization; buffering
latency zero does not imply zero phase/group delay. Generic stages can have other
demands under the same protocol.

The caller selects an EOF policy during preparation: no appended tail, or a bounded
declared tail policy. No algorithm chooses infinite drain or undocumented padding.
With an appended tail, total produced frames can exceed real input frames; drain
then consumes zero real frames and reports its actual produced count.
Examples preserving clip duration select no appended tail and explicitly accept
truncation; reference-fidelity experiments must inspect the omitted decay and
clicks. Query/advance semantics, final suffixes and event watermarks remain those
of the generic contract.

Input-frame events describe **targets**, with a declared transition policy and
duration. A zero-duration event requests an immediate change only when supported
by the selected realization; there is no blanket click-free promise. Interrupted
ramps begin from the current control state, and simultaneous events use stable
order. Rate/configuration epochs prevent reuse on a reinterpreted timeline.

Reaching zero live does not automatically discard excited filter state, mute a
tail or route around the stage. The selected transition defines how state reaches
neutral behavior; transparent steady-state/initial unity and transient continuity
are separate acceptance checks. Explicit bypass likewise preserves its declared
latency/state behavior. Preprovision any two-instance transition; do not allocate
or silently fall back to a different sound when its capacity is unavailable.

All requirements queries, preparation, binding, updates, processing, drain and
teardown use caller-provided storage. A rejected prepared update leaves active
configuration untouched; a runtime failure reports actual prefix progress. No
hardware access, executor or asynchronous I/O dependency follows from this profile.

## What would prove this profile ready

Before freezing it, settle the sound surface and measured limits with the owner;
compare digital response/transients and moving controls against the chosen
reference. Exercise neutral startup, zero/full/intermediate strengths, reset,
interrupted/simultaneous events, invalid samples on every channel, view layouts,
fractional/endpoint rates, long silence and both tail policies. Prove partition
equivalence and allocation-free sizing/lifetime behavior through the real runner.
Include EQ-03 after a buffering predecessor with final input, and EQ-04 on every
channel under in-place/out-of-place execution, checking untouched output suffixes.
Record performance/footprint for selected precision, controls and channels. These
are future implementation/acceptance gates; no such runtime evidence exists yet.

The [software-only verification](../research/projects/smartvektor/software-verification.md)
now supplies private-model evidence for sampled numerical and storage/window/
failure behaviors, including EQ-03/EQ-04 scenarios. It does not implement the whole
profile or discharge the real-runner, curve, transition and shipping gates above.

Follow-up [refactor evidence](../research/projects/smartvektor/code-refactor.md)
covers the extracted `signal-filter` primitive and the specific test-model
reset/history-projection/cold-crossfade policies. This supplies transition
evidence for those mechanisms; the full sample-indexed automation profile,
default contour calibration and generic graph runner remain separate work.

The [WAV composition](../research/projects/smartvektor/wav-example.md) now uses
public caller-backed `audio-process`, `filter-design` and `smartvektor` components,
with reusable `wav` and `audio-sample` boundaries. It exercises fixed controls and
arbitrary extra bands in a bounded-memory file path. This does not discharge
sample-indexed automation, general graph scheduling or original-ZO calibration.
