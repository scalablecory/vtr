# 0061: Reusable WAV and caller-backed file audio processing

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: none; ad-hoc SmartVektor branch
- Governs: `examples/contour-wav/`, `libraries/media/audio-process/`,
  `libraries/media/audio-sample/`, `libraries/media/contour/`,
  `libraries/media/filter-design/`, `libraries/media/wav/`

The owner requested WAV support, sample-format conversion, and a text-configured
WAV-to-WAV SmartVektor app. Container framing, sample encoding and signal
processing have different reuse and failure contracts; none needs filesystem I/O.

Use separate experimental portable components: `audio-sample` for numeric/sample
encoding, `wav` for incremental RIFF/WAVE and header writing, `filter-design` for
analog first/second-order bilinear transforms, positive Hurwitz cubic factoring
and peaking sections, `audio-process` for bounded interleaved frame execution,
and `contour` for enhancement-profile preparation, initially the hypothetical
patent-inspired reference. The owner selected the name Contour on 2026-12-11;
SmartVektor and DigiZoid ZO remain inspirations rather than the engine identity.
The hosted example owns file handles and explicitly checked allocations. A
memory-source/sink twin executes the same composition.

Alternatives were a monolithic file effect, duplicating test-only helpers in the
app, runtime Python coefficient generation, or forcing a large generic graph
implementation before a working file path. None gives the required independent
reuse with a small executable path. The shipping cascade exposes one-frame
window requirements, partial progress and caller-owned typed state/scratch;
the broader graph protocol and live control timeline remain separate planned work.

Read PCM8/16/24/32, IEEE float32/64 and matching-valid-bit extensible variants.
Skip metadata in bounded windows and validate trailers; reject unsupported
compressed/64-bit/big-endian containers and multiple data chunks. Write extended
formats/fact where required; float32 is default so DSP headroom is retained.
Integer clipping is explicitly selected, never an automatic noise/limiter policy.
Input float16 is not an offered WAV format. No resampling or noise injection.

The patent model uses the documented hypothetical values, continuous bass/treble
and polarity compensation before dry/wet strength mixing; it is not a production
ZO calibration. Four sections preserve the derived sixth-order transfer without
requiring a general runtime polynomial root solver. Extra independently tunable
peaking bands have caller-bounded count rather than a fixed two-knob architecture.

References: [Microsoft RIFF](https://learn.microsoft.com/en-us/windows/win32/xaudio2/resource-interchange-file-format--riff-),
[WAVE layout](https://www-mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/WAVE.html),
[W3C peaking EQ formulas](https://www.w3.org/TR/audio-eq-cookbook/).
From-scratch code, no copied implementation or new runtime third-party dependency.
