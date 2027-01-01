# media

Color, text on a framebuffer, and audio signal processing: from section arithmetic up to
the Contour enhancement profile. Each library's README cites the decision records behind
it. Most libraries here are portable and allocate nothing (storage belongs to the caller),
but for a sound in memory and files by name (`audio-sample`'s `sound`, `wav`'s `file.hpp`).
The hosted client presentation contract `audio-output` is the exception; all but `text-grid`,
`canvas` and `signal-resample` are header-only.

To change a sound, start with [`audio`](audio/USAGE.md); the others are its parts, or go
deeper.

| Library | What it is for |
|---|---|
| [`audio`](audio/README.md) | Effects by name for a sound that plays or a whole recording: filters, gain, a compressor, a limiter and another sample rate in a chain that can be changed while it runs; a player |
| [`audio-effect`](audio-effect/README.md) | An effect with knobs as one struct, played by one thread and turned by another; for Windows' own audio with `hal/windows/audio-effect-windows` |
| [`audio-output`](audio-output/README.md) | Hosted client audio presentation contract: exact rate and channels, bounded variable callback blocks, shutdown and statistics |
| [`color`](color/README.md) | Typed color values and spaces, conversions planned at compile time, differences, gamut mapping, pixel formats, Y'CbCr, BT.2100 HDR |
| [`theme`](theme/README.md) | A color theme derived from one color, with overrides, checked at compile time for contrast and color blindness |
| [`signal-filter`](signal-filter/README.md) | Second-order sections run over any row of numbers, independent of audio formats and sample rates |
| [`text-grid`](text-grid/README.md) | A scrolling text grid in the vtr-8x16 font over a caller's framebuffer, any 8-8-8 or bit-mask pixel format |
| [`canvas`](canvas/README.md) | Anti-aliased shapes, linear-light blending and text on a back buffer, presented to a framebuffer; the zoned display of the log's operations |
| [`raster`](raster/README.md) | How much of each pixel a smooth line, a dashed one or the area between two curves covers, in the caller's memory |
| [`filter-design`](filter-design/README.md) | Filters by name as section coefficients, and their response |
| [`audio-sample`](audio-sample/README.md) | PCM and float sample conversion, dither, and the units and sounds that the others share |
| [`wav`](wav/README.md) | WAV files, whole, by blocks, or without files; their samples through `audio-sample` |
| [`audio-process`](audio-process/README.md) | Running a cascade of sections over interleaved float32 frames, in caller storage |
| [`audio-transition`](audio-transition/README.md) | Structural changes to a running cascade between two banks |
| [`signal-envelope`](signal-envelope/README.md) | How loud a signal is just now, and smoothing |
| [`signal-resample`](signal-resample/README.md) | A signal at another sample rate, block by block, all memory inside |
| [`gain-curve`](gain-curve/README.md) | A bounded compression transfer curve, and the factor it gives |
| [`audio-dynamics`](audio-dynamics/README.md) | A linked dynamic band: envelope and curve driving a filtered band's gain |
| [`audio-meter`](audio-meter/README.md) | Sample peak, DC and RMS meters over caller storage |
| [`contour`](contour/README.md) | The Contour enhancement profile: its preparation over the libraries above |

## How they depend on each other

Inside the area (`a <- b` means b depends on a); everything also uses `core` or `fmath`:

```text
signal-filter   <- filter-design, audio-process, audio-dynamics, audio-meter, audio, contour
audio-process   <- audio-transition, contour
filter-design   <- audio-dynamics, contour, audio
signal-envelope <- audio-dynamics, audio
signal-resample <- audio, wav
gain-curve      <- audio-dynamics
audio-dynamics  <- audio, contour
audio-sample    <- wav, audio-meter, audio
audio-meter     <- audio
audio           <- contour, audio-effect
color           <- theme
text-grid       <- canvas
```

The `DEPS` of each `CMakeLists.txt` are the source.
What a library does not depend on is part of its contract: `audio-dynamics`'s control
evaluation (`control.hpp`) needs no audio filter, and `contour`'s default header carries
no dynamics (`<vtr/contour/dynamics.hpp>` is a separate opt-in).

## Shared conventions

Two levels (decision 0247). `audio`, `wav`'s files, `signal-filter`'s `chain`,
`signal-envelope`'s `follower` and `audio-sample`'s `decoder` keep what they need inside,
take any sample, and count what they had to replace. The rest, below, refuses and says why:

- **Caller-backed and synchronous.** A processor reports what it needs
  (`requirements`), is bound to caller storage (`bind`), processes, and is `reset` or
  `unbind`-ed. It keeps no views after a call returns, starts no coroutine and has no
  in-flight operation, so cancelling is returning.
- **Prepared, then run.** Coefficients and curves are prepared and checked first
  (`filter-design`, a plan); the per-frame path takes only prepared values and rejects
  aliasing between the plan, the state and the samples at `bind`.
- **Frames.** Samples are interleaved; a frame is one sample per channel and is
  committed whole or not at all.
- **Faults are sticky.** An arithmetic fault commits no partial output frame and stays
  until `reset` or a new `bind`.
- **Levels in dB** in `audio-dynamics` are per-channel mean square: a constant unit
  amplitude is 0 dBFS, a full-scale sine -3.0103 dBFS. In `audio` they are peaks, and that
  sine is 0 dB. Check another library's README before assuming either.
- Ten of the audio libraries name their sources `tests/test.cpp` and
  `benchmarks/bench.cpp`: a file name in a log does not say which library it is, the
  directory does.
