# Contour WAV example

Bounded-block file processor composing `wav`, `audio-sample`, `filter-design`,
`audio-process` and `contour`. These are independent portable library
components under `libraries/media/`; only this app owns filesystem I/O and heap
allocation. It never reads the whole audio stream into memory.

Build and run from the repository:

```sh
python3 tools/check.py build contour_wav
build/linux-gcc/vtr/contour-wav/contour_wav input.wav output.wav examples/contour-wav/default.conf
```

The output path must be new. The app rejects an existing file, including aliases
of the input. On read/write/processing/close failure it removes the incomplete
output it created (or reports the path if cleanup fails). Exit 0 means success;
exit 1 reports a named error; exit 2 shows usage.

Input accepts PCM8/16/24/32 and IEEE float32/64 RIFF/WAVE, including extensible
PCM/float with valid bits equal to container bits. Channels are preserved;
10–192 kHz rates are processed without resampling. Compressed WAV, RF64/RIFX and
multiple audio data chunks are rejected. Unknown metadata is skipped and not
copied. Declared chunk sizes, payload truncation, padding, trailer chunks and
extra bytes beyond RIFF are checked.

What it does to the sound is [`contour`](../../libraries/media/contour/README.md): much
more deep bass, voices as they were, and treble if you ask for it. It adds no noise,
saturation or limiter.

The small UTF-8/ASCII config uses `key = value`, `#` comments and decimal numbers:

```ini
bass = 0.8
treble = 0.3
room = on
strength = 1
gain_db = 0
output = float32
clipping = reject
tail_frames = 0
band = 80, 0.7, 3
band = 3000, 1.0, -2
```

`bass` and `treble` are the two knobs of the library, from 0 to 1. A `bass` of 0.6 is
yellow, 0.8 orange and 1 red; 0 adds nothing. A `treble` of 1 is as strong as a `bass` of
1. `room = on` turns the music down by as much as the loudest pitch goes up, which is
8.6 dB for yellow, 12 for orange, 14.9 for red and 14.9 for a treble of 1, so that loud
music does not crackle; `off`, as without the key, leaves that to you.
[default.conf](default.conf) is yellow with room. `movement`, from -1 to 1 and 0 without
the key, moves the bass knob with each blow of the bass: 1 is deeper as it rings, -1
deeper as it hits. `room = on` counts it. It takes 32 channels at most. `strength` mixes
the sound as it came with the one of Contour: 0 is the sound as it came, bit for bit, and
1 is Contour alone. Each repeated `band` is an additional peaking EQ specified as
frequency Hz, Q and dB; frequency must be below Nyquist, Q positive, gain within ±120 dB.
There is no fixed band count: caller storage and the app's 64 KiB text limit bound it.
Duplicate scalar keys, unknown keys and invalid/nonfinite numbers fail, rather than being
silently ignored.

`gain_db` follows the blend, adds to what `room` does, and accepts -120..60 dB. Output
formats: `pcm8`, `pcm16`, `pcm24`, `pcm32`, `float32` (default), `float64`. Floating
output preserves finite values above full scale. Integer output rejects overrange samples
unless `clipping=hard` explicitly selects hard clipping. Integer quantization is nearest,
ties away from zero, with no dither. Float32 processing reduces PCM32/float64 precision as
expected. Downstream playback can still clip float values above one; choose gain/headroom
deliberately. No automatic limiter hides numerical faults.

`tail_frames` explicitly appends zero input (default zero preserves duration).
The app preflights the RIFF output byte count. Runtime work uses 256-frame blocks:
3+band-count coefficients, channel-count × section-count binary64 states,
channel-count double scratch, 256 × channel-count float32 samples and
256 × channel-count × 8 byte workspace. All allocation failures are checked before
opening output. All library calls remain allocation-free.

The memory-source/sink simulated twin (`contour_wav_sim`) runs the same `app.hpp`
composition under partial reads/writes and failures. The CLI integration test decodes PCM
and float output independently in Python, checks bypass/DSP, the two shipped config files
on a loud deep tone, config errors, truncation and input/output alias preservation. The
curves themselves are tested in the library, against a reference of 100 digits; fuzz
targets cover WAV, sample decoding and config parsing. Exact validation results and open
performance measurements are tracked in the owning
[plan](../../plan/adhoc/smartvektor-patents.md).

## In a web page

`page/` is the same program for a browser, built on the preset `wasm`; the website's page
of Contour uses it. The file never leaves the browser.

- `page/visitor.hpp` goes through a file with `app.hpp`'s own `render`, and has a sentence
  for each file that it cannot take. It finds how high the samples get in three rounds,
  each with one of the loudest settings: Contour with the movement at either end, and the
  ordinary boost. Player and saved file are turned down by that, so with one treble every
  setting is equally loud at 1 kHz; a setting that needs more room after all gets it in
  the file. `page/worker.js` runs it beside the page and reads the file piece by piece.
  Three workers share the rounds, at five places of the treble, first without any.
  `page/level.js` puts together what they found and has what lies between the places: a
  song is not quieter for a treble that is not turned up. A page that knows the level of a
  song asks for none. The visitor writes the ordinary boost of the player, too, which the
  command does not have.
- `page/live.hpp` plays a sound through Contour, with a switch between the song as it is,
  with Contour, and with an ordinary boost that is as strong at 60 Hz
  (`page/ordinary.hpp`: a peak that stands there, and Contour's own treble), all equally
  loud at 1 kHz. It has two levels. The steady one is that of the visitor above. At the
  loud one, all three begin 3 dB down, or less where the steady one is, and
  `audio::headroom` ([audio](../../libraries/media/audio/README.md)) takes them down
  together by 1 dB a second while any of them has no room. A peak that comes sooner is
  pressed by a limiter that looks 10 ms ahead, in what is heard alone. After two seconds
  of a pause it begins anew; a jump keeps the level. A saved file always has the steady
  level. `page/player.js` runs it in the browser's audio thread. It measures how
  long a block takes there and does no more at once than fits in a third of the time: on a
  slow computer a turned knob is heard later, and nothing crackles. When not even the
  least work fits, it says so, and the song goes on as it is.

The result with Contour is the command's, byte for byte, with `bass`, `treble`,
`movement`, the `gain_db` that the page names, and `output = pcm16` or `pcm24`:
`contour_wav_same_as_page` compares the two. `contour_page_visitor_test` and
`contour_page_live_test` test the two headers on a computer, `contour_page_test` and
`contour_live_page_test` the scripts in a browser. `contour_page_fuzz` gives the visitor
any bytes as a file; the two scripts are not fuzzed, since they pass on the bytes of the
file and look at none. The mutations are in `page/tests/mutations.json`.

## Optional bass dynamics

Append `--meter` to the command to report each channel's processed float32 sample
peak, DC, RMS, frame count and over-unity count before output encoding. The report
includes a sample-peak gain recommendation; no gain is applied. This is not a
reconstructed true-peak or loudness meter. Integer encoding/clamping can change
the final WAV's metrics. Metered and unmetered runs produce identical audio.
The reusable implementation is the independent `audio-meter` library. The app's
optional synchronous render observer compiles away for ordinary simulated callers.
The generic `render_with_stage` helper preserves selected typed stage failures
by value, including nested serial paths in `stage_detail`. Existing diagnostics
show the leaf dynamics cause and outermost stage index; the no-stage error type
and layout stay unchanged. Observer rejection stops before encoding/writing the
current block; an already-written WAV header is not rolled back by the helper.

Use [bass-dynamics.conf](bass-dynamics.conf) as an experimental starting point:

```sh
build/linux-gcc/vtr/contour-wav/contour_wav input.wav output.wav examples/contour-wav/bass-dynamics.conf
```

This applies a fixed-pole dynamic bass band after static EQ and before global
strength/output gain. It reduces sustained energy above threshold and relaxes
that reduction during rising energy. It does not boost attacks above the static
contour. All channels share a mean-power detector/gain; opposite-polarity channels
do not cancel in detection. The library separately supports explicit link groups.

| Key | Meaning / accepted domain |
| --- | --- |
| `dynamics_amount` | [0,1], default 0 disables the stage |
| `dynamics_frequency_hz`, `dynamics_q` | Center strictly between zero and Nyquist; positive Q |
| `dynamics_threshold_db` | Post-EQ band mean-square level, -600..600 dBFS |
| `dynamics_ratio` | At least one; one gives no reduction |
| `dynamics_knee_db`, `dynamics_range_db` | Soft-knee width and maximum reduction, 0..120 dB |
| `dynamics_punch` | [0,1] onset relief, not positive attack boost |
| `dynamics_fast_ms`, `dynamics_body_ms` | Positive power time constants; body greater than fast |
| `dynamics_engage_ms`, `dynamics_recover_ms` | Positive dB gain-smoothing time constants |
| `dynamics_relief_rise_ms`, `dynamics_relief_fall_ms` | Independent onset-relief time constants, positive; defaults 5/30 ms |
| `dynamics_control_ms` | Live amount/punch ramp duration, positive; default 10 ms (file settings initialize immediately) |
| `dynamics_onset_db`, `dynamics_onset_width_db` | Nonnegative onset threshold and positive transition width |
| `dynamics_floor_db` | -600..0 dB control floor; does not gate audio |

Tau is time to reach 1-1/e of a step, not a hold or full-settling time. A full-scale
sine is -3.0103 dBFS in this power-level convention. Threshold depends on the
post-EQ signal, so the example is only a place to start from. Global strength
zero uses the original dry path and needs no dynamics workspace.

The selected application path queries C band states, one five-double group state,
one separate group-geometry object, C band doubles and one energy double in
addition to existing storage. There is no lookahead or added buffering
latency. Histories still affect response and explicit zero tails. Libraries allocate
nothing; the host checks every additional allocation before creating output.

Gain modulation can create harmonics/IMD and transient overshoot. Bounded gain
is not a peak limiter, and a causal recovery cannot guarantee unchanged kicks
arriving over preexisting reduction. Integer clipping policy remains explicit.
The [artifact investigation](../../research/projects/contour/artifact-validation.md)
quantifies recovery with default versus faster existing timing controls, confirms
strong folding at extreme near-Nyquist/microsecond settings, and records the
meter/headroom scope. Those corners do not have a general antialias guarantee.

Implementation boundaries: `config.hpp` parses settings, `prepare.hpp` prepares
the composition, `io.hpp` handles bounded partial transfers/WAV inspection, and
`app.hpp` orchestrates rendering. Render/preparation errors retain their base
category plus origin and optional typed filter/dynamics details by value. The
CLI prints named causes and available stage/channel/group context.
