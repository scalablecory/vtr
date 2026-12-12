# 0064: Caller-backed bass dynamics and optional wet frame stages

- Status: proposed
- Date: 2026-12-12
- Phase: none; Contour ad-hoc branch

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
