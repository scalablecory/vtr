# audio-sample

Status: experimental (0.1.0).

Target `vtr::audio-sample`, include `<vtr/audio_sample/convert.hpp>`.

Untrusted input: yes
Footprint gate: `audio-sample_footprint`

PCM8 unsigned, signed little-endian PCM16/24/32, IEEE float32/64 and float32
sample blocks. Container-independent; depends only on core and fmath.

Entry points: `bytes_per_sample`, `decode`, `encode`. PCM full-scale divisor
is 2^(bits-1); negative full scale is -1, positive maximum is below 1. PCM8 is
offset binary. Encoding rounds nearest, ties away from zero; +1 maps to the
largest positive code. Float32 input cannot retain all PCM32/float64 precision.
Float encodings preserve finite amplitudes above one and signed zero. All bytes
are explicitly little endian; no unaligned typed loads.

Nonfinite values, float32 overflow, invalid formats/sizes, short output and overlap
are rejected before any output is written. Integer output rejects amplitudes
outside [-1,1] unless the caller explicitly selects `clipping::hard`. No dither,
noise injection, automatic normalization or floating-point mode changes.

## Ownership

Synchronous; input/output views are not retained after a call.
All library storage belongs to the caller. No heap allocation, exceptions,
coroutines, OS API, global mutable state or background work. Cancellation is
returning from the synchronous call; there is no in-flight operation to reclaim.

## Limits and frames

No internal allocation or coroutine frames. Limits and rejected domains are stated above; sample blocks use caller spans.

## Known hazards

Integer quantization adds error without dither; hard clipping is deliberately
nonlinear. Float32 conversion loses low bits from PCM32/float64 and can underflow
tiny float64 samples. Callers must supply valid, disjoint spans and exclusive
writable output. Arithmetic assumes IEEE nearest rounding and gradual underflow.

## Not supported

Resampling, device/file I/O, automatic loudness, dither and noise shaping.

## Verification

All five `sample_test` cases pass GCC, optimized Clang and ASan, including every
PCM16 code and transactional rejection checks. The full component gate and
independent review pass; the standalone example is `sample_example`.
Fuzz/mutation and composition evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
`sample_bench` provides the first benchmark target; quiet-machine baseline
numbers remain pending and no throughput claim is made from smoke runs.
