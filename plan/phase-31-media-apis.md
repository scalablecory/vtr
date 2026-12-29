# Phase 31: APIs from their examples, sound and pictures

The part of [phase 12m](phase-12m-apis-from-examples.md) for audio, signals and pictures.
12m says how an item runs and when a component has reached its goal; it holds here
unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batches 11 and 12, audio, signals and pictures (from phase 12m)

*7 done: [in full](done/phase-20-storage-time-media-apis.md).*

Decision 0247 has the design for the eleven audio and signal components, a twelfth,
`audio`, on top of them, the two parts it is built in, and which of the wishes below it
does not follow. Not `color`, `theme` and `text-grid`.

- [x] Part two of 0247, items 14 to 20 (2026-12-24): loudness by BS.1770-6 and the peak
      between the samples, the player, `switcher`, `hold_back` and `contour::enhancer`.
      `contour_wav` keeps the lower calls; the record says why.
  - [ ] The EBU's test signals 7 and 8, and the recordings of ITU-R BS.2217, are not tried
        against `loudness`: they have to be fetched, and their licences looked at.
  - [ ] No loudness range (LRA, EBU Tech 3342).

- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `decode<b8g8r8x8, srgb>(one)` breaks 2: wanted `from_hex(one)` for a color kept as
        `0xrrggbb`. (Hex text and `0x1f78b5_srgb` came with 12g's (j6a), in `hex.hpp`.)
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `shade[0] += step; // lightness` breaks 2: wanted a name for each coordinate.
      - "wants lookup tables for 8- and 10-bit inputs, which the library does not build
        yet" breaks 4: wanted a table that the library builds for a pixel format; a
        `gamut_map` takes about 20 us for a color that does not fit.
      - Holds 3: another space, white, number type or pixel format is another template
        argument or a struct of the user's own, and no call changes.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `theme` ([guide](../libraries/media/theme/USAGE.md)): a theme that costs a large
      program nothing to compile, and nothing to share. Target example:
      examples/theme_target.cpp (new): two files that share a theme, with no struct filled
      by hand.
      - `consteval app_colors pick(theme::mode now)` breaks 1: wanted `struct app_colors :
        theme::table<ground, text, accent, lane> {};`, filled by the library.
      - "Compiling a theme takes seconds" breaks 4: wanted under half a second. Most of it
        is Oklch arithmetic in `fmath`, step by step in the compiler's interpreter.
      - Holds 2: one object has both modes, and `colors[accent][now]` reads as what it is.
      - Holds 3: a color, a rule, a role, a set or a requirement of the program's own is one
        more call on the recipe. Holds 5: no example works around anything.
- [x] wav (guide): graded shippable (2026-12-24): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A recorder that was switched off can leave a header that says 0 bytes of
            sound, with all of it behind. `open` takes that for an empty file:
            `filter_hum` writes 0.0 seconds and ends with 0 (tried, 2026-12-26). Wanted:
            read to the end when the file's own size is 0 too, as with 0xFFFFFFFF, and an
            error or a flag when `data` says 0 and bytes follow.
- [x] audio (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] Echo and reverb want memory of the caller's in a chain (0247, "Not now").
- [ ] `audio-process` ([guide](../libraries/media/audio-process/USAGE.md)): a box with
      named knobs that turn while it plays. Target example: examples/process_target.cpp
      (new): the telephone in stereo, in one object that holds its memory, its strength
      turned during the song, and the fuzz as a function given to it.
      - [x] `workspace<Sections, Channels>` holds the memory (0247 item 19). As one object with
            knobs, the telephone is a chain of `audio`.
      - `if (!effect.bind(telephone, 1, memory, 1, 2.5)) // all of it, 2.5 times as loud`
        breaks 2: wanted `bind(telephone, {.channels = 1, .strength = 1, .gain = 2.5}, memory)`.
      - `bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing`
        breaks 1: wanted a stage that is only `process`, or only a function.
      - `const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was`
        breaks 4: wanted `box.set_strength(0.5)`, which glides there.
      - Holds 3: filters, channels, block sizes and a stage of one's own each change one
        argument or type.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/test.cpp`.
- [ ] `audio-dynamics` ([guide](../libraries/media/audio-dynamics/USAGE.md)): a band that
      works as soon as it is made, on blocks. Target example: `examples/band_steady.cpp`: a
      booming note held with one object and one call for each block.
      - [x] `hold_back` in a chain of `audio`, on as soon as it is written, and
            `workspace<Channels, Groups>` for the band by itself (0247 item 19). `amount`
            keeps its default of 0: `contour_wav` relies on it.
      - [x] `config::bass_notes(73)` and `config::hiss()`, the same as `audio`'s
            `holding::bass_notes()` and `holding::hiss()`, whose `.notice` says how soon a
            note counts. The numbers are proposals, for ears to judge.
      - [x] `duck` in a chain of `audio`: `music.process(block, voice)`.
      - `band.reset(); // else each later frame is refused too` breaks 5: wanted the frame
        refused and the next one welcome.
      - Holds 2: a chain's band has a pitch, a level and a time with units, and the fields
        of `config` have their unit in the name.
      - Holds 4: detection in the band, linked channels, an onset kept, a controller for
        another sound, and its gain to look at.
      - Held by the release check: `tests/control.cpp`, `tests/test.cpp`.
- [x] audio-meter (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A longer filter in `true_peak`, if it costs little: a reader with 400 samples
            finds up to 1.3 dB more in noise up to half of the rate.
- [ ] `audio-transition` ([guide](../libraries/media/audio-transition/USAGE.md)): "play
      this now", as one call. Target example: `examples/change_many.cpp`: a player whose
      button is pressed at any time, the last press winning, with no class of the
      program's own.
      - [x] `switcher`, whose wish waits, and `shape::equal_power` (0247 item 18).
      - "A failed `process` is sticky until `reset`" breaks 5: wanted the sample silenced
        and counted, as in `audio`.
      - [x] The switcher works out from the filter how long it runs unheard, by
            `signal-filter`'s `time_constant`, as `audio`'s chain does.
      - Holds 1: two calls are all there is, `play` and `process`, and the memory is inside.
      - Holds 2: a strength, a gain, a fade and a shape are named fields.
      - Holds 4: a wish at any time, several filters, any effect of the program's own by way
        of `processor`, and fades for like and for unlike sounds.
      - Held by the release check: `tests/test.cpp`.
- [x] signal-resample (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A processor without a floating-point unit wants a shorter filter.
- [ ] `contour` ([guide](../libraries/media/contour/USAGE.md)): one object, whose knobs
      are a listener's. Target example: `examples/contour_first.cpp`: a recording with
      much more deep bass, and room made for it, in one line.
      - [x] `enhancer`, with its two knobs from 0 to 1, `yellow`, `orange` and `red`, and
            `room` (decision 0260).
      - `vtr::audio::apply(*band, vtr::audio::gain(-vtr::contour::room(orange)), orange);`
        breaks 3: the room is for the worst tone, so most recordings get softer than they
        must. Wanted: a call that makes just the room that this recording needs.
      - Holds 1: one line in a chain, or around a whole file.
      - Holds 2: a setting is one word, and the middle stays as loud as it was.
      - Holds 4: the knobs turn while the music plays, from no change at all to the most.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
- [ ] `text-grid` ([guide](../libraries/media/text-grid/USAGE.md)): text at a place, more
      letters, and what was drawn. Target example: examples/grid_target.cpp (new): a
      thermostat on a small display, its temperature changed in place, "Küche" in its
      title, and only the rows that `paint` names sent.
      - "glyphs beyond the font" breaks 4: wanted Latin-1 at least, as an option, and a
        font of the program's own.
      - "Cursor movement, escape sequences" breaks 4: wanted
        `screen.put(3, 10, "21.4 °C", {});` in rows kept free of the log.
      - `if (!std::ranges::equal(now, old)) {` breaks 5: wanted
        `for (const auto rows : screen.paint()) display.send(rows);`.
      - `const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];`
        breaks 2: wanted `screen.text(row)`.
      - `const framebuffer_view view{` breaks 2: wanted
        `framebuffer_view view(pixels, {.width = 480, .height = 160}, rgb_888);`, which
        would also check the size of `pixels`.
      - `log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};`
        breaks 1: wanted `auto logger = log::to(clock, sink);`.
      - Holds 3: another display is another view, and the log and its task are added
        without a change to the grid.
- [ ] `raster` ([guide](../libraries/media/raster/USAGE.md)): a drawing said once, and shapes
      with corners. Target example: examples/raster_target.cpp (new): the tide gauge of
      `examples/raster_file.cpp` with its line told once, and an arrow at its last value.
      - `line.stroke(places, 3, raster::ends::round);` breaks 1: the program says it twice,
        once to count. Wanted: a call that takes the drawing and a way to get memory, such as
        `raster::shape line(width, height, draw, get_bytes);`.
      - "corners (a curve is always smooth" breaks 3: wanted `shape.fill(corners)`.
      - Holds 2: a line is one call with its places and its width, and a share is a number
        from 0 to 1.
      - Holds 4: dashes, ends, areas and columns are there for who asks, and pixels of any
        kind.
      - Holds 5: no example reaches inside the library or works around a defect.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 20, contour (guide):
  - [ ] How strong the default is, and whether the treble's curve is right, is for the
        owner's ears (`examples/contour_listen.cpp` writes files to hear). Phase 13d,
        section 5, has it.
