# 0083: First parametric EQ reference profile

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: none; ad-hoc `research/smartvektor-patents`
- Governs: `libraries/media/contour/`

## Context

The owner requires continuous strength, arbitrary controls, a built-in bass/treble
configuration, float32 audio at 10–192 kHz and caller-owned storage. Decision 0082
defines the generic streaming protocol. The [profile](../parametric-eq-profile.md)
turns remaining ordinary API questions into a concrete design while measured ZO
curves/character remain unknown. Hardware minimum contour is not unity bypass.
ZD-01 proves a rounded expanded binary32 representation can be unstable; ZD-02
distinguishes transform correctness from same-Hz fidelity.

## Alternatives

1. Mandatory master × per-section strengths: simple for dB gain but does not
   describe general coupled contours, cutoff/Q changes or nonlinear effects.
2. Per-control response mappings and explicit preset macros: matches arbitrary
   knobs without prescribing one control per section or hidden master state.
3. Force binary32 everywhere to match I/O: less reference cost but conflates
   representation with demonstrated coefficient-precision hazards.
4. Use binary64 for the numerical reference, then compare deployment profiles:
   stronger starting reference at greater arithmetic/state cost; no blanket safety.
5. Silently clamp/sanitize invalid values or output overflow: convenient but changes
   sound and hides admitted-domain/numeric failures.
6. Explicit validated domains and failure progress: visible errors and validation
   cost, with required caller-backed staging for atomic multichannel output.
7. One implicit EOF behavior: simpler configuration but either truncates decay or
   appends duration without the caller selecting that consequence.
8. Caller-selected bounded EOF policy: explicit length/decay tradeoff under 0082.

## Decision

Propose alternatives 2, 4, 6 and 8 for the first reference. The built-in exposes
bass and treble, initially neutral, with continuous `[0,1]` strengths. Custom
controls retain declared physical units/mappings. An explicit macro can control
the whole preset; no mandatory master multiplier or generic hidden coloration.

Use float32 frame I/O, binary64 controls/design/reference coefficients/state and
arithmetic. Compare SOS/state-space realizations and deployed precision using
stored-coefficient, transient, sound and cost evidence. Do not generalize the
fixed hypothetical probes into a full-domain safety claim or force unselected
precision implementations into every consumer.

Support planar/interleaved views, positive configured channel counts, separate
channel state and shared controls without implicit channel/rate conversion. The
built-in must prepare throughout the entire requested rate interval using a
documented rate-dependent surface. Custom unrepresentable physical-Hz values
are rejected unless an explicit adaptive/rate-relative mapping is selected.
Actual corner/mapping/fidelity limits remain sound-reference work.

Validate input-frame domains before local admission, preserve actual chain-level
external progress, and validate final finite float32 range before output narrowing
or frame commit. All-channel staging belongs in reported caller-backed scratch.
Failures remain sticky under 0082. Caller-selected EOF distinguishes length-
preserving truncation from bounded appended decay; no implicit infinite drain.
Live zero/bypass does not automatically erase excited state or change latency.

## Consequences and evidence

- Ordinary control/audio/lifecycle choices are concrete enough to review without
  inventing original-ZO parts or deciding its preferred character from marketing.
- Reference binary64 state/arithmetic and validation have costs. Measure supported
  targets, soft-float cases, workspace, selected channel/control counts and callback
  work before choosing deployment defaults or making a real-time claim.
- The built-in curves, full endpoints, rate adaptation, transition algorithms,
  numerical/artifact limits and hardware/owner comparisons remain unresolved.
  This record creates no DSP implementation or accepted sound target.
- [EQ-01 through EQ-04](../../plan/reviews/2026-12-11-eq-profile.md) were recorded
  before response: tail counts, full-range default, local/external failure counts
  and float32 output narrowing. The profile incorporates their required contracts;
  runtime tests remain future work.
