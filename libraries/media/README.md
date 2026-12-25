# media

Color, text on a framebuffer, and audio signal processing: from section arithmetic up to
the Contour enhancement profile. Each library's README cites the decision records behind
it. Every library here is portable and allocates nothing (storage belongs to the caller),
and all but `text-grid` and `canvas` are header-only.

| Library | What it is for |
|---|---|
| [`color`](color/README.md) | Typed color values and spaces, conversions planned at compile time, differences, gamut mapping, pixel formats, Y'CbCr, BT.2100 HDR |
| [`theme`](theme/README.md) | A color theme derived from one color, with overrides, checked at compile time for contrast and color blindness |
| [`signal-filter`](signal-filter/README.md) | Normalized second-order section arithmetic, independent of audio formats and sample rates |
| [`text-grid`](text-grid/README.md) | A scrolling text grid in the vtr-8x16 font over a caller's framebuffer, any 8-8-8 or bit-mask pixel format |
| [`canvas`](canvas/README.md) | Anti-aliased shapes, linear-light blending and text on a back buffer, presented to a framebuffer; the zoned display of the log's operations |
| [`filter-design`](filter-design/README.md) | Preparing section coefficients (the design step), checked before any processing |
| [`audio-sample`](audio-sample/README.md) | PCM and float sample conversion |
| [`wav`](wav/README.md) | RIFF/WAVE files, their samples through `audio-sample` |
| [`audio-process`](audio-process/README.md) | Running a cascade of sections over interleaved float32 frames, in caller storage |
| [`audio-transition`](audio-transition/README.md) | Structural changes to a running cascade between two banks |
| [`signal-envelope`](signal-envelope/README.md) | Power estimates and smoothing |
| [`gain-curve`](gain-curve/README.md) | A bounded compression transfer curve |
| [`audio-dynamics`](audio-dynamics/README.md) | A linked dynamic band: envelope and curve driving a filtered band's gain |
| [`audio-meter`](audio-meter/README.md) | Sample peak, DC and RMS meters over caller storage |
| [`contour`](contour/README.md) | The Contour enhancement profile: its preparation over the libraries above |

## How they depend on each other

Inside the area (`a <- b` means b depends on a); everything also uses `core` or `fmath`:

```text
signal-filter   <- filter-design, audio-process, audio-dynamics
audio-process   <- audio-transition, contour
filter-design   <- audio-dynamics, contour
signal-envelope <- audio-dynamics
gain-curve      <- audio-dynamics
audio-dynamics  <- contour
audio-sample    <- wav
color           <- theme
text-grid       <- canvas
audio-meter: nothing in the area
```

The `DEPS` of each `CMakeLists.txt` are the source.
What a library does not depend on is part of its contract: `audio-dynamics`'s control
evaluation (`control.hpp`) needs no audio filter, and `contour`'s default header carries
no dynamics (`<vtr/contour/dynamics.hpp>` is a separate opt-in).

## Shared conventions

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
  amplitude is 0 dBFS, a full-scale sine -3.0103 dBFS. Check another library's README
  before assuming the same.
- Ten of the audio libraries name their sources `tests/test.cpp` and
  `benchmarks/bench.cpp`: a file name in a log does not say which library it is, the
  directory does.
