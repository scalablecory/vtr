# WAV and file-audio composition review

Independent read-only review by `wav_review`, 2026-12-11, recorded before fixes.
Scope: all new headers/sources/tests/fuzz/examples/benchmarks/CMake/docs in
audio-sample, wav, filter-design, audio-process, smartvektor and the WAV app.
Float32 is the sample I/O contract; binary64 coefficients/state are deliberate.
The main build is still running; this initial finding uses a separate bounded
`tools/probe.py` reproduction, without mutating repository files.

## WAV-R1: Zero strength still evaluates a failing wet cascade

Confirmed. `audio-process/cascade.hpp` evaluates every wet section before
selecting dry output at strength zero. A valid stable section
`{DBL_MAX,0,0,0,0}`, float input 2, strength 0 and gain 1 binds successfully,
then returns sticky arithmetic overflow, consumed 1/produced 0 and leaves output
unchanged instead of the representable dry result 2. The independent probe
`/tmp/wav-review-bypass.cpp` exits 1 and reports
`bind=1 failed=1 consumed=1 produced=0 error=8 input=2 output=-7`.
Strength is fixed at bind, so no live-update continuity requires evolving the
wet state during bypass. Skip wet arithmetic at zero strength and retain an
overflowing-wet/finite-dry regression; validate input/gain/output as usual.
