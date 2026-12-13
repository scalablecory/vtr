# wav

Status: experimental (0.1.0).

Target `vtr::wav`, include `<vtr/wav/wav.hpp>`.

Untrusted input: yes
Footprint gate: `wav_footprint`

Portable RIFF/WAVE container reader and header writer, separate from sample
conversion and file I/O. Depends on core and audio-sample. Entry points:
`reader::window/feed/ready/info/data_bytes/resume_after_data/complete`,
`header_bytes`, `write_header`, `validate`.

Supports little-endian PCM8/16/24/32 and IEEE float32/64, classic fmt and
WAVEFORMATEXTENSIBLE with matching valid/container bit counts and PCM/float GUID.
Checks channels, rate, byte rate, alignment, channel mask, RIFF/chunk extents,
padding, duplicate fmt/data and integral frames. Unknown metadata is skipped in
bounded windows, before and after data. Reader stops at the first data header;
caller reads exactly the declared payload, then calls resume_after_data and feeds
pad/trailer windows until complete. finish accepts a complete preamble or trailer;
it cannot verify payload bytes the caller has not actually read.

Writer emits extensible fmt for >2 channels, PCM24/32 or a channel mask; float
includes an extended fmt and fact count. Frame count is known in advance. Caller
writes the payload and a final pad byte if its size is odd. Classic float fmt16
and missing fact are tolerated on input for interoperability; writer uses the
specified extended fmt/fact. No compression, RIFX, RF64/BW64, wavl, valid-bit
packing, multi-data concatenation or metadata preservation.

## Ownership

Synchronous; input/output views are not retained after a call.
All library storage belongs to the caller. No heap allocation, exceptions,
coroutines, OS API, global mutable state or background work. Cancellation is
returning from the synchronous call; there is no in-flight operation to reclaim.

## Limits and frames

Classic RIFF 32-bit byte lengths; fixed 40-byte fmt/header accumulator in the caller-owned reader object, at most 4096 requested skip bytes. No payload buffering.

## Known hazards

The reader validates container geometry; it cannot check payload bytes managed by
the caller. Consume exactly the declared payload before resuming trailer
validation, then verify actual EOF separately. The writer needs the final frame
count in advance and cannot emit files exceeding classic RIFF's 32-bit lengths.

## Not supported

Compressed WAV, 64-bit RIFF variants, arbitrary metadata roundtrip and sample-rate conversion.

## Verification

All six `wav_test` cases pass GCC, optimized Clang and ASan, including every
header split and 2,160 independently derived trailer combinations. The full
component gate and independent review pass; the standalone example is `wav_example`.
Fuzz/mutation and independent CLI decoding evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
`wav_bench` provides the first benchmark target; quiet-machine baseline numbers
remain pending and no throughput claim is made from smoke runs.
