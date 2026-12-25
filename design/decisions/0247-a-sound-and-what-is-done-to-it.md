# 0247: A sound, and what is done to it, in the words of a musician

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (batches 11 and 12)
- Governs: `libraries/media/audio-dynamics/`, `libraries/media/audio-meter/`,
  `libraries/media/audio-process/`, `libraries/media/audio-sample/`,
  `libraries/media/audio-transition/`, `libraries/media/contour/`,
  `libraries/media/filter-design/`, `libraries/media/gain-curve/`,
  `libraries/media/signal-envelope/`, `libraries/media/signal-filter/`,
  `libraries/media/wav/`, libraries/media/audio/ (new)

## Context

The eleven audio libraries are parts with good arithmetic: checked settings, exact frames,
memory of the caller's. A person who wants a recording without its rumble has to put them
together, and their guides (12l) show what that takes:

- **A file is a header and bytes.** Three notes in a WAV need the header's size, a buffer
  of bytes, a conversion and a check for each. Reading takes a loop that feeds a parser
  and a second one that counts bytes down.
- **A filter is a number of arrays.** `cascade` wants states, scratch and sections, each
  of the right size, before the first sample.
- **What people ask for by name is missing.** There is no low-pass, no high-pass, no notch
  and no shelf, no loudness in LUFS, no peak between the samples, and no dither.
- **The pieces do not go together.** Each has its own `bind`, `process` and error, and the
  program writes the class that holds them. Changing a sound while it plays takes a class
  of forty lines.
- **One bad sample ends the sound.** After a NaN, `cascade` and `processor` refuse every
  frame until the program calls `reset`.

The wishes are Claude's, from writing the guides. The owner has not asked for them. The
target programs are in `plan/adhoc/scratch-audio-targets.md` until each is its component's
example. They compile on GCC 14 and Clang 20 against declarations without bodies.

Bounds: the lower calls stay as they are, with their guides' promises. A program that uses
none of this does not change by a byte. `examples/contour-wav` stays on the lower calls.
Decisions 0061, 0084 and 0085 stand.

### What others do

Read on 2026-12-24: their documents and their licences, no code. Nothing is copied.

| | licence | taken | not taken |
|---|---|---|---|
| JUCE, `dsp` | AGPLv3 or commercial | a chain is one type, made of its processors' types, and prepared, processed and reset as one | `prepare` as a call that can be forgotten; numbers without a unit; wrapping a mono filter by hand to have two channels |
| miniaudio | public domain or MIT-0 | a filter changes its settings and keeps what it remembers; processing in place | a configuration object for each thing; an encoder that does not convert |
| libsndfile | LGPL | samples are floats whatever the file holds; the source may be the program's own | clipping as a switch, whose default its manual does not say; a dither command that is "not implemented" |
| FAUST's libraries | several, by function | ratio, threshold in dB, attack and release in seconds, in this order | a language of its own; the unit only in the documentation |
| SoX | not checked | dither by itself when bits are lost, and a word about samples that were cut | effects as text |

## Alternatives

- **The friendly calls in each library, and nothing on top.** A program of ten lines would
  then name six libraries with six namespaces, and the chain has no home: `audio-process`
  is what the dynamics and the transitions build on.
- **One library in place of the eleven.** Each is useful alone: `signal-filter` cleans a
  heartbeat at 500 samples a second, and that is no audio.
- **Units everywhere, as types.** The parts that are mathematics take a rate and a pitch
  as any other numbers. There the unit is in the field's name (`.hz`, `.db`), as today.
- **`<chrono>` for every time.** It costs each file that includes it about two seconds
  (decision 0242, item 9). Item 3 takes its durations without including it.
- **A loop over blocks** (`for (auto block : reader.samples())`, as the plan has it). A
  file that is cut off ends such a loop as a whole one does, and the check that follows is
  the line that gets left out. Item 6 has one call whose result says both.
- **An exception from `load`.** A file comes from somebody else, so what is wrong with it
  is a value (decision 0096, item 4), as `read_pem` has it. A disk that is full is this
  machine's own trouble, and would throw by the same item. `save` returns it as a value
  all the same, since `wav` has only values until phase 13j's E9 converts it whole.
- **A refused block for a NaN, as today.** On a stage, one bad sample would silence the
  sound, or the program would play what was in the buffer.
- **Letting it through.** A recursive filter keeps a NaN for ever.
- **Coefficients that move from one filter to the next.** Cheap, but a filter whose
  coefficients move is a third filter, and nothing says that it is stable. Two filters
  that run side by side and are faded are both known.
- **A chain put together while the program runs**, as a list of pointers. It needs memory
  and a virtual call for each block. The types say what is in it, and the compiler sees
  through them. The program that needs the list has the parts.

## Decision

### Rules shared by all of them

- **1. A new component, `audio`,** is what a program includes: the effects, the chain and
  the player, in one namespace that has the names of the others too (`audio::loudness`).
  It depends on the parts, and no part depends on it. It allocates nothing and links
  without an operating system. Files stay in `wav`.
- **2. Where the unit is.** In the parts that are mathematics (`signal-filter`,
  `filter-design`, `gain-curve`, `signal-envelope`) it is in the name: `.hz`, `.db`,
  `_seconds`. Where there is sound it is in the type.
- **3. `80_Hz`, `3.4_kHz`, `-24_dB`, `-16_LUFS`,** in `<vtr/audio_sample/units.hpp>`. A
  bare number is no unit, so `gain(0.5)` does not compile: it could mean half as loud, or
  half a decibel. Two loudnesses do not add up, and their difference is in decibels, so
  `gain(-16_LUFS - loudness)` is right by its type. A level and a change of level are both
  decibels, as on a mixing desk. Times are `std::chrono`'s (`5ms`), or
  `duration(0.005)` in an image.
- **4. What is not a number is silence, and is counted.** Every new call that takes
  samples does so: files, chains, meters and players. What comes out is always finite. A
  sample beyond the range of `float` becomes the largest that there is, and counts too.
  Nothing has to be reset.
- **5. The same sound in any pieces.** A block of one sample, or of a thousand, gives the
  same bits, which the tests compare. An empty block does nothing. A block that ends in
  the middle of a frame is a mistake of the program, and panics.

### Part one: files, and the chain

- **6. `wav`: `load`, `save` and `open`** in `<vtr/wav/file.hpp>`. `load(path)` gives a
  `sound`: samples, rate, channels. `save(path, sound)` writes 32-bit floats, which lose
  nothing and cannot clip (decision 0061); `{.format = wav::pcm16}` is for players that
  know nothing else. `open(path)` is for what is longer than memory: `each_block(f)`
  gives it in pieces, and `save(path, input, options, f)` writes it as `f` has changed it.
  Both results must be looked at, and say when the file was cut off.
  - `save` writes beside the file, under the name with `.part` at the end, and renames at
    the end. If it fails, the old file is as it was. The file that is being read is
    refused as the one to write.
  - `create(path, layout, options)` is for a recorder: `write(block)`, `finish()`. The
    lengths in the header are 0xFFFFFFFF until `finish`, so what is there after a crash
    can be read to its end.
  - The same without files, over the program's own source or memory: `wav::input<Source>`
    in `<vtr/wav/input.hpp>`, which allocates nothing, and `from_bytes` and `to_bytes`.
  - `reader` takes two kinds of file that it refuses today: a length of 0xFFFFFFFF, read
    to the end of the source, and a last pad byte that is missing.
- **7. `audio-sample`: `decoder`** takes bytes that are cut anywhere and keeps the part of
  a sample. `encode(format, sound, bytes, dither)` adds triangular dither for 8 and 16
  bits, from the first sample that does not fit the format. So a file of 16 bits that
  nobody has changed is saved with the same bits. The noise has a fixed start, and the
  same input gives the same file. `name(format)`. `sound`, `mono(rate)`, `stereo(rate)`.
- **8. `filter-design`: the filters by name:** `low_pass`, `high_pass`, `band_pass`,
  `notch`, `low_shelf`, `high_shelf`, and `peaking` with named fields. For steeper ones,
  `butterworth_low_pass<4>` and `butterworth_high_pass<4>` give the sections. The pitch
  that is named is exact at every sample rate; near half of the rate the curve is narrower
  than the textbook's, which the guide shows. `bilinear` takes the pitch to keep.
  `response_db(sections, rate, hz)`.
- **9. `signal-filter`: `chain<N>`** keeps its state: `clean(sample)`. `change(sections)`
  goes on from the last samples (`project_state`). A set that is not stable is refused,
  and the old one goes on.
- **10. `signal-envelope`: `follower(rate, times)`**, with `follow(sample)`, or
  `follow(block, channels)`, where the loudest channel counts, and `level_db()`, which
  stops at -120 dB unless the program names another floor. `.hold_seconds` keeps a peak.
- **11. `gain-curve`: `gain(level_db)`** is the factor itself, with `.makeup_db` in it.
  Minus infinity is a level like others, and is not cut. The other functions stay.
- **12. The effects:** `low_pass`, `high_pass`, `notch`, `band_pass`, `peak`, `low_shelf`,
  `high_shelf`, `gain` and `compressor`. `high_pass<4>(30_Hz)` is steeper: the order is in
  the type, so a filter has the memory that it needs and no more. A compressor's level is
  the loudest channel's peak, a sine that touches full scale being 0 dB, and all channels
  get the same gain, so the picture between the loudspeakers stays. Attack and release are
  the times to 63 % of the way.
- **13. `audio::chain`** is made of a sound's form and the effects:
  `chain voice{talk, high_pass(80_Hz), gain(6_dB)}`. The form is a `sound`, a file that is
  open, or `stereo(48000)`. Everything is inside the object. `process(block)` is for
  blocks, and `apply(sound)` for a whole one.
  - An effect may be the program's own: a function of one sample, or an object with
    `process`. It has to be `noexcept`, or it does not compile, with a sentence that says
    why.
  - `set(high_pass(100_Hz))` turns the effect of that kind; `set<1>(...)` names it by its
    place, and must be used where there are two of a kind. The old and the new filter run
    side by side for 20 ms and are faded. What is asked meanwhile waits, and the last wish
    wins. A setting that the sample rate cannot have is refused, and the old one stays.
  - `set_strength(0.5)` is the way between the sound as it came and as it goes out. It
    glides.

### Part two: loudness, and from one sound to another

- **14. `audio-meter`: `loudness`** is that of ITU-R BS.1770: `momentary()` (0.4 s),
  `short_term()` (3 s), `integrated()` (all of it, with both gates). There is no answer
  before there is enough sound, or when all of it is under -70 LUFS. The filters for other
  rates come from the standard's own at 48 kHz, taken back to the analog circuit and
  forward again. Steps are of 10 ms, since the EBU's test 14 starts its tones at any
  multiple of 20 ms, and the usual 100 ms would read 0.6 dB too little there. All blocks
  of a program would be a memory without end, so they are summed in 1,000 classes of 0.1
  LU. Each class keeps its exact power, so only the blocks in the one class where the
  relative gate falls can be counted wrongly.
- **15. `true_peak`** looks between the samples, as Annex 2 says, with a filter of our
  own. `meter<N>` holds its memory, takes blocks, and has `rms_db()` and `peak_db()`.
- **16. `loudness_of(sound)` and `true_peak_of(sound)`.**
- **17. `audio::player`:** `play(sound)`, `fade_to(other, 2s)`, `stop(1s)`, `fill(block)`.
  Nothing begins or ends without a fade, 10 ms at least. Two sounds that have nothing to
  do with each other fade with equal power, two versions of the same sound linearly
  (`audio-transition` gets `.shape`). A wish during a fade waits for its end, and the last
  one wins. The player reads the program's sounds, which must stay until they are no
  longer played; a temporary one does not compile.
- **18. `audio-transition`: `switcher<sections, channels>`** holds both effects inside:
  `play(filters)`. It is for whoever uses this library without `audio`.
- **19. `hold_back(73_Hz, {...})`** is the band of `audio-dynamics` as an effect.
  `workspace<channels>` there, and `workspace<sections, channels>` in `audio-process`,
  replace the arrays for programs that stay below.
- **20. `contour::enhancer`** has knobs in decibels, relative to the middle at 1 kHz,
  which go up when turned up: `{.bass_db = 5, .treble_db = 6, .hold = true}`. It goes into
  a chain. `controls` stays, with its question in phase 13d.

### The audio thread

A sound card asks for a block and waits for no one. What may be called there:

| | on the audio thread | allocates | throws | work |
|---|---|---|---|---|
| `chain.process`, `player.fill`, `loudness.process`, `true_peak.process`, `follow` | yes | no | no | a fixed amount for each frame, and twice a filter's while it is changed |
| `chain.set`, `set_strength`, `player.play`, `fade_to`, `stop` | yes | no | no | that of one filter's design |
| `loudness.momentary`, `integrated` | yes | no | no | up to 300, and 1,000 additions |
| making a chain, a player or a meter | before | no | `invalid_argument` | one design for each filter |
| `chain.apply`, `loudness_of`, `true_peak_of` | no | no | `invalid_argument` for another form | the whole sound |
| `load`, `save`, `open`, `each_block`, `write` | no | yes | only for want of memory | a disk's |

No call takes a lock. An object belongs to one thread at a time. A knob that another
thread turns is an `std::atomic<float>` of the program's, which the callback reads for
each block, as the telephone does. Setting the same value again is one comparison.

The numbers of a filter that dies away become so small that a processor computes them a
hundred times slower. A chain sets what is below 1e-60 to zero. That is far below the
smallest `float`, and it is done at every 64th frame of the sound and not of the block, so
rule 5 holds.

Tests hold all this: `noexcept` by the compiler, `operator new` that fails the test, and
`tools/perf/insn.py` on blocks of silence, of noise, of a tail that dies away and of NaN,
where none may cost much more than the noise.

### Who owns the memory

| | memory | without the heap |
|---|---|---|
| filters, effects, chains, players, meters | inside the object. A `loudness` is about 19 KB | the same |
| a chain made of a `sound` or a file | room for 8 channels | `mono(rate)`, `stereo(rate)`, `layout<N>`: room for so many |
| `load`, `sound`, `to_bytes` | a `std::vector`, which grows with what was read and not with what the header claims | `wav::input<Source>`, with a block of the program's |
| `player` | the program's sounds | the same |

### Side by side

| | a file | a chain | a meter | the player |
|---|---|---|---|---|
| an empty sound | loads and saves | does nothing | no loudness, a peak of -120 dB | has ended at once |
| mono or stereo | as in the file | both the same; a sound with other channels than the chain's is refused by `apply` | one channel has 3 dB less than the same in two, as the standard says | mono goes to every loudspeaker; stereo to a mono player is refused |
| another sample rate | as in the file | made for it; `apply` refuses another | made for it | refused: "this sound has another sample rate than the player" |
| a block of one sample | the same | the same bits | the same numbers | the same bits |
| a NaN | silence, and counted; `save` counts too | silence, and counted | silence, and counted | silence, and counted |
| too loud | floats keep it; 8 to 32 bits cut it and count | goes on, since a later effect may turn it down | shown, over 0 dB | goes on |
| a file cut off | `load` refuses: "the file ends too early". `each_block` gives what is there, and then says so | | | |
| more than 8 channels | loads | refused, unless `layout<N>` has the room | the same | the same |
| a pitch over half the rate | | making it throws; `set` refuses and the old one stays | | |
| over 4 GiB | `save` and `write` refuse before the first byte that does not fit | | | |

### Not now

| | what it would take | who decides |
|---|---|---|
| another sample rate, converted | a resampler that streams, with its delay: phase 13d, section 4 | the lead, as the next batch of these libraries. It is the gap that a user meets first |
| a limiter | a delay in the chain, for looking ahead, and a peak between the samples | the lead, after the resampler, which has the same delay |
| RF64, for files over 4 GiB | a second form of the header, fuzzed | the lead, when someone records for so long |
| echo and reverb | memory of the caller's in a chain | the lead |
| music from the disk while it plays | a source that gives blocks, and a thread or the executor behind it | the lead, with a sound card's driver |
| title and artist of a file | keeping the blocks that `wav` passes over | the lead |

### The cut

Part one is items 1 to 13, part two 14 to 20, each with its gates, guides and examples.
Part one alone is worth having: it is (a) to (c) of the batch for files and effects, and
the chain. If part two has to be cut, item 18 goes first, then 20.

### What the plan asks for and does not get

| wanted | why not |
|---|---|
| a loop over a file's blocks | it hides a file that is cut off (item 6) |
| a stage of `audio-process` that is only `process` | a stage that does not say what memory it uses is refused on purpose (decision 0084). A chain takes a function |
| `bind` of `audio-process` with named fields | the chain has no `bind` |
| `amount = 1` as the default of `audio-dynamics` | the default is an effect that does nothing (decision 0085), and `contour_wav` relies on it. `hold_back` is on |
| `processor` that goes on after a refused frame | the state may have moved already, so going on would hide it. In a chain nothing is refused |

## Consequences

The first program of every audio guide becomes shorter, and says what it does in the words
of its reader. There are two levels: the new one, whose every call works on any input, and
the parts, which refuse and explain. The guides of the parts say so in their first lines.

A new component is one more to keep. A chain is a type for each combination of effects,
so a program with twenty different chains has the code of twenty.

The rule about NaN hides a broken source from a program that does not look at the count.
The count is the result of `process`, and the guide shows it.

We revisit item 14's classes when a measured sound is off by more than the 0.1 LU that the
EBU allows, and item 12's 20 ms when a change is heard.

## Evidence

Nothing is built. Before an item counts as built:

- **Loudness:** signals 1 to 6 and 9 to 14 of EBU Tech 3341 (November 2023), within 0.1
  LUFS, and 15 to 23 for the peak, within +0.2 and -0.4 dB. All are made by the test. 7
  and 8 are recordings that have to be fetched, and are left out, which the README says.
  The filters at 48 kHz against the tables of BS.1770-4; the text of BS.1770-5, the
  current one, could not be fetched, and what it changed is to be looked up first.
- **Filters:** the response of each against the analog formula in `long double` at 8 to
  192 kHz, and the sound of a sine against `response_db`. No comparison with a C library.
- **Compressor:** the curve on sines, and attack and release at 63 %.
- **Dither:** the mean and the variance of the error on a slow ramp, and a file of 16 bits
  that comes back with the same bits.
- **Changes:** the largest step between two samples during `set` and `fade_to`, against
  that of the sound itself, with the presses at every place of a fade.
- **Files:** `wav_fuzz` gets the new paths, each file cut at every byte, and a disk that
  is full at each write.
- **Any input:** a fuzz target feeds a chain any bits as floats, in any pieces, and any
  settings. Everything that comes out is finite, and the same in one piece.
- **Size:** the DSP parts link without a heap on the two 32-bit presets, and
  `hello_web` does not change.

The unit types were tried before this was written: as plain structs they took
`gain{0.5}` for half a decibel, on both compilers. With `explicit` constructors neither
takes it, nor one unit for another.

Sources, read on 2026-12-24: ITU-R BS.1770-4 (October 2015); EBU Tech 3341 (November
2023); the documents of [JUCE](https://juce.com/tutorials/tutorial_dsp_introduction),
[miniaudio](https://miniaud.io/docs/manual/index.html),
[libsndfile](https://libsndfile.github.io/libsndfile/api.html) with its
[commands](https://libsndfile.github.io/libsndfile/command.html),
[FAUST](https://faustlibraries.grame.fr/libs/compressors/) and
[SoX](https://man.archlinux.org/man/sox.1), the last by a search's excerpts only; the
licence files of JUCE, miniaudio and libsndfile in their repositories.
