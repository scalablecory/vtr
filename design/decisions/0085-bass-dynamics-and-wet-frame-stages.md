# 0085: Caller-backed bass dynamics and optional wet frame stages

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-12
- Phase: none; Contour ad-hoc branch
- Governs: `libraries/media/audio-dynamics/`, `libraries/media/gain-curve/`,
  `libraries/media/signal-envelope/`

The owner requested implementation of the analyzed bass punch/body separation.
Use independent signal-envelope, gain-curve and audio-dynamics packages. A fixed
normalized bandpass and linked fast/body power estimates drive bounded sustain
reduction with onset relief. Gain modulation does not reprepare the patent model
or move filter poles. Positive attack boost and lookahead are outside this causal
cut/relief implementation; its limitations are explicit in the analysis.

Extend audio-process with a statically selected wet-frame stage. The base empty
stage adds no state or recurring work. Selected stages execute on binary64 frames
before the global strength mix, output gain and float32 conversion. Stage borrows
participate in alias/bind validation; output stays frame-atomic, while admitted
state may advance on failure. Existing static behavior and zero-strength wet
bypass remain intact. This is serial frame composition, not a complete graph runner.

All variable storage is queried and supplied by callers. The WAV application owns
allocations and selects its dynamic path only when amount is positive. Default
configuration remains static. Controls and per-band link groups are explicit;
the example links all channels by power and never sums waveforms for detection.

Alternatives: automate the circuit bass knob, duplicate a Contour-only block
runner, add an intermediate float32 stage, or hide a compressor inside the static
section kernel. These either change the reference, duplicate lifecycle policy,
add avoidable rounding, or couple reusable primitives to one effect.

See [analysis](../../research/projects/contour/bass-dynamics.md) for reference
probes, causal attack/recovery constraints, artifact limits and acceptance work.

## API-reviewed follow-through (2026-12-12)

The owner delegates the self-review improvements after asking for API review
before implementation. The [contract](../../plan/adhoc/smartvektor-patents-api-review.md)
and [independent review](../../plan/reviews/2026-12-12-contour-api.md) precede runtime
edits. Named workspaces separate exclusive state/scratch from channel geometry.
The independently usable power controller smooths sustain and onset relief
separately. Live amount/punch targets use finite admitted-frame ramps, preserving
history; structural changes retain explicit prepare/rebind semantics.

Selected serial stages validate access-aware conflicts and return typed bind and
runtime details by value. Default/untyped cascades keep their existing base-only
error interface and footprint. Fixed-length homogeneous composition is sufficient
for the concrete two-band caller; no type erasure, allocation, heterogeneous graph
or implicit coefficient crossfade is introduced. Core owns shared byte overlap
checking; gain-curve owns prepared constant transfer arithmetic. WAV parsing,
preparation, bounded I/O and rendering have separate headers.
