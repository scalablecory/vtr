# First EQ profile design review

Index: ids `EQ-`. Subject: The first EQ profile design.

2026-12-11. Fresh read-only review of `design/parametric-eq-profile.md`, checked
against `design/streaming-filters.md`, the owner's plan requirements and the
ZD-01/ZD-02 numeric findings. The profile was read in full; related documents
were checked for the relevant contracts. No runtime exists. These are incomplete
specification mechanisms with concrete failure scenarios, not confirmed code bugs.
This report is committed before their design response.

## EQ-01: One-to-one processing must exclude appended tail counts

The profile says the causal reference consumes/produces equal frame counts but
also allows an appended tail. After N real frames followed by T synthetic drain
frames, total produced can be N+T. Scope 1:1 to real-input processing, and preserve
the generic distinct consumed/produced reporting during drain. Test both explicit
EOF choices, including empty final input and partially accepted final windows.

## EQ-02: The built-in default needs the full sample-rate support obligation

Rejecting a custom physical frequency at/above Nyquist is coherent. Rejecting the
built-in two-control default at 10 kHz because an original treble feature lies
above 5 kHz would contradict the requested support. Require a documented
rate-dependent built-in response surface that remains preparable over the whole
interval, with effective parameters reported and declared fidelity limits. Exact
curves/adaptation still require research/selection; do not silently relocate a
custom physical-Hz request or claim identical hardware response beyond Nyquist.

## EQ-03: Invalid-frame prefix is local; chain input may already be accepted

Example: a buffering identity stage copies 64 frames before the EQ discovers a
NaN at frame 8. The EQ must not admit its invalid frame, but the chain cannot
report only eight external frames consumed and ask for replay of the other 56.
External progress follows actual acceptance, including internal buffering.
Clarify stage-local input rejection versus chain external counts and sticky
recovery. Test a buffering predecessor and the same scenario with a final marker.

## EQ-04: Finite internal output can overflow the float32 conversion

Binary64 state/arithmetic does not ensure a result fits in float32. A finite
value above float32's finite range can become infinity when narrowed. Specify a
numeric error before committing that output frame, without silent clamp/Inf.
Validate every channel before committing the frame; any frame/tile staging must
be in reported caller-backed workspace, not a channel-sized hidden stack array.
The processor may already have accepted input/changed state: report actual input
and prior valid output counts, then require the declared failure recovery.
Test failure on each channel, output suffix untouched, in-place and buffered
paths, and gain/transition peaks beyond a downstream stage's admitted domain.

## Other findings and scope

No contradiction found in the profile's per-control strength/explicit macro
arrangement, binary64 numerical reference with float32 I/O, declared capacity and
unused-feature costs, caller-selected tails, or distinction between steady neutral
behavior and an excited filter reaching zero live. The profile remains a concrete
proposal; the original/2.x/FS distinction and missing hardware sound data remain.

Add EQ-01 through EQ-04 to the plan and address them at specification level. Runtime
acceptance is still untested. Do not mark the hardware-fidelity/desired-character
gates complete from this review or the prior 15 research tests.

Independent follow-up checked the response and policy record (now decision 0083
after renumbering to avoid a concurrent main-branch record). EQ-01 through EQ-04
are resolved at specification level, with no new material contradiction found.
Full-rate adaptation numbers, sound surfaces, transition algorithms, numeric/artifact
limits and runtime evidence remain missing; no sound-fidelity claim is closed.
