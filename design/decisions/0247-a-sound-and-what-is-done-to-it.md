# 0247: A sound, and what is done to it, in the words of a musician

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24; how
  Contour's two knobs and its `hold` should sound stays open, for the owner's ears)
- Date: 2026-12-24
- Phase: 12m (batches 11 and 12)
- Governs: `libraries/media/`, `libraries/media/audio/`,
  `libraries/media/audio-dynamics/`, `libraries/media/audio-meter/`,
  `libraries/media/audio-process/`, `libraries/media/audio-sample/`,
  `libraries/media/audio-transition/`, `libraries/media/contour/`,
  `libraries/media/filter-design/`, `libraries/media/gain-curve/`,
  `libraries/media/signal-envelope/`, `libraries/media/signal-filter/`,
  `libraries/media/signal-resample/`, `libraries/media/wav/`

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

The frictions are Claude's, from writing the guides. The direction is the owner's, from
the request that these libraries came from (2026-12-10,
`plan/adhoc/smartvektor-patents.md`, "Request"):

> it should not perform any of its allocation. it should get its buffer from its caller,
> but it should tell its caller how much buffer it needs.

> it must communicate how much window it needs, and then be able to move the window
> forward.

> i'm interested in developing a sort of 'connectable streaming filters' concept into the
> library. a bit like sox? but in code. this should be the first component that does that.

The target programs were compiled on GCC 14 and Clang 20 against declarations without
bodies before anything was built. Those of part one are its components' examples now.
Those of part two are in revision 13f59afd8, in the file scratch-audio-targets.md of the
ad-hoc plans.

Bounds: the lower calls stay as they are, with their guides' promises. A program that uses
none of this does not change by a byte, but for the two kinds of file that `wav`'s
`reader` takes from now on (item 6). `examples/contour-wav` turns to the new calls in
part two if its output keeps every bit. If not, it stays, and this record says why.
Decisions 0061, 0084 and 0085 stand.

### The owner's connectable filters, and decision 0082

Decision 0082 is the open proposal for the third wish: filters that take and give
different numbers of samples, report the window and the memory they need, and are run by a
scheduler. `audio::chain` is the part of it for effects that give one frame for each
frame.

| the owner's wish | in `audio::chain` |
|---|---|
| connectable, like SoX but in code | yes: effects side by side in one line, a function of the program's among them. A chain in a chain is not there yet |
| it allocates nothing, and tells its caller how much buffer it needs | the memory is in the object, which is the caller's to place: on the stack, in a static, in an arena. `sizeof` tells how much, when the program is compiled |
| it tells how much window it needs | one frame, always, and a block of any size |
| a delay, another sample rate, a tail that goes on after the sound | no |

What is left of 0082 for the third row and the last is what the resampler needs, which is
the next batch. It can join without breaking a program, because an effect in a chain is
only a description (item 13): the chain makes the running part from it, and that part says
what it is. One that says nothing gives a frame for a frame, at once, which is every one
of this record and every one that a program has written. One with a delay says so, and
then the chain has a `delay()`, holds back the unchanged sound of `set_strength` by as
much, and `apply` takes the delay out again. One that changes the rate gives the chain a
`process(in, out)` with the numbers taken and given and an `end(out)` for the tail, as
0082 has them, and `process(block)` in place no longer compiles for that chain, with a
sentence that says why. So 0082 stays open, for that and for graphs.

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
- **A new filter that takes over what the old one remembers** (`project_state`), in place
  of the unheard run of item 13. Measured (Evidence): from a notch at 60 Hz to one at 50,
  the hum is still back at 3 dB under its full level, and from a flat setting to a
  high-pass it is worse than a cold start. It is exact only where both filters do the same
  to the sound. `signal-filter`'s `change` works so, for one sample at a time, and its
  comment says this.
- **A chain made of a file by the constructor**, as this record first had it. A pitch that
  a recording's rate cannot have, or a ninth channel, would end the program by an
  exception that no line of it mentions.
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
  Both results must be looked at. When the input was cut off, `each_block` says so after
  the last piece, and `save` completes the output with what was there and says it in its
  result: `saved->cut_off`. `load` refuses such a file.
  - Title and artist are not kept, so saving over the original loses them. The guide says
    so beside the call.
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
  Minus infinity is a level like others, and is not cut. The other functions stay. It is a
  type of its own, `leveler`, made by `leveler::prepare`. A make-up gain in `compression`
  would be a field that `audio-dynamics`, which stores one for each band, has no use for:
  it would grow every band, and be dropped there without a word.
- **12. The effects:** `low_pass`, `high_pass`, `notch`, `band_pass`, `peak`, `low_shelf`,
  `high_shelf`, `gain` and `compressor`. `high_pass<4>(30_Hz)` is steeper: the order is in
  the type, so a filter has the memory that it needs and no more. A compressor's level is
  the loudest channel's peak, a sine that touches full scale being 0 dB, and all channels
  get the same gain, so the picture between the loudspeakers stays. Attack and release are
  the times to 63 % of the way. `.threshold` means the same everywhere in `audio`:
  `audio-dynamics` counts the same sine as -3 dB, and `hold_back` (item 19) converts.
  - The peak is that of the last one to two spans of 12.5 ms, so that the gain does not
    follow each wave of a bass, from 40 Hz up. The release begins that much later, 12.5 to
    25 ms.
  - While a setting changes, the results of the two curves are mixed for 20 ms, and not
    their numbers: a threshold and a ratio that are both half way can cut more than either
    setting does. A wish that comes meanwhile waits, as a filter's does.
- **13. `audio::chain`** is made of a sound's form and the effects, which are descriptions
  without a state: `chain voice{stereo(48000), high_pass(80_Hz), gain(6_dB)}`. Everything
  that runs is inside the object. `process(block)` changes a block in place.
  - **A form that comes from a file gives a value.** `chain_for(concert, effects...)`
    returns a chain or a refusal, whose text names the effect and the rate: "the high
    shelf at 8000 Hz needs more than 16000 samples a second, and this sound has 11025".
    `apply(sound, effects...)` does the same for a whole sound in memory, and changes it.
    The constructor takes only a form that the program wrote, `mono(48000)`,
    `stereo(48000)` or a `layout<N>`, and throws. It does not compile for a sound or a
    file, so the way that is not looked at does not exist.
  - An effect may be the program's own. A function gets one sample and gives one. An
    object with `process(std::span<double> frames)` gets a piece of the sound, whole
    frames with the channels side by side, 64 frames at most. If it has a
    `start(rate, channels)`, that is called once, when the chain is made. Both must be
    `noexcept`, or it does not compile, with a sentence that says why.
  - `set(high_pass(100_Hz))` turns the effect of that kind; `set<1>(...)` names it by its
    place, and must be used where there are two of a kind. A setting that the sample rate
    cannot have is refused, and the old one stays.
  - **A changed filter is settled before it is heard.** The new one runs beside the old
    for seven of its own time constants, and only then the sound is faded over in 20 ms.
    That is 16 ms for a high-pass at 100 Hz, and 450 for a notch at 50 Hz with a q of 10,
    so a narrow or a deep filter answers a knob later. It then differs from a filter that
    had been running all along by less than a thousandth of the sound's peak, 60 dB down.
    That is accepted because the difference lies under the fade of the sound itself and
    dies away in the same time constant. The run is 10 s at most, enough for a notch at 20
    Hz with a q of 80. A wish that comes meanwhile waits, and the last one wins. If each
    wish began the run anew, a knob that is turned without a pause would never be heard.
  - A gain, a threshold and `set_strength(0.5)`, which is the way between the sound as it
    came and as it goes out, need no run. They glide in 20 ms.
  - Limits: a rate from 1 to 10,000,000, 32 effects, a q of at most 1000 and 120 dB either
    way. With them, no sum in a chain can leave `double`, whatever comes in.

### Part two: loudness, and from one sound to another

- **14. `audio-meter`: `loudness`** is that of ITU-R BS.1770-6 (December 2026), the
  edition in force: `momentary()` (0.4 s), `short_term()` (3 s), `integrated()` (all of
  it, with both gates). There is no answer before there is enough sound, or when all of it
  is under -70 LUFS.
  - The filters for other rates are fitted, so that each pitch weighs what it does at 48
    kHz: within 0.014 dB at 8 kHz, and 0.0005 dB from 22,050 Hz on. The usual way, back to
    the analog circuit and forward again, was tried and is 0.2 dB off at 8 kHz.
  - Above 48 kHz the edition's Attachment 2 asks for a low-pass before all else, which the
    editions before it did not have. Its table 6, for 96 kHz, has a formula, which serves
    every rate: 301 samples long at 96 kHz, and it costs more than the rest together. A
    program that never meets such rates writes `loudness<2, 48000>` and is without it.
  - The readings step 10 ms, since the EBU's test 14 starts its tones at any multiple of
    20 ms, and the usual 100 ms would read 0.6 dB too little there. The blocks of
    `integrated` step 100 ms, as the standard says.
  - All blocks of a program would be a memory without end, so they are summed in 1,000
    classes of 0.1 LU. Each class keeps its exact power, so only the blocks in the one
    class where the relative gate falls can be counted wrongly.
  - The standard weighs the loudspeakers at the sides by 1.41 and leaves out the one for
    effects in the bass. So one channel and two are taken as they are, and more only with
    a layout that says which is which (`surround_5_1(48000)`).
- **15. `true_peak`** looks between the samples, as Annex 2 says, with a filter of our
  own. `meter<N>` holds its memory, takes blocks, and has `rms_db()` and `peak_db()`.
- **16. `loudness_of(sound)` and `true_peak_of(sound)`.** The first is a loudness or the
  reason why there is none, as a sentence: silence, half a second that is too short, a
  file's rate, six channels that nobody named.
- **17. `audio::player`:** `play(sound)`, `fade_to(other, 2s)`, `stop(1s)`, `fill(block)`.
  It acts when it is told.
  - A sound that begins in silence begins as it was recorded: no fade takes the attack
    from a drum. `play` over another sound fades that one out in 10 ms.
  - `stop` acts at once, during a fade too: it fades what comes out.
  - `fade_to` during a fade acts at once as well. A voice is a place in a sound and a
    gain, so there is room for four, and each goes on from the gain that it has: the
    mixture goes as it is, and the new sound comes. Only when all four are heard the wish
    waits until the first has gone, and then the last one wins.
  - Nothing is faded at the seam of a sound that is played `again`. The last sample is
    followed by the first, so whether it clicks is up to the recording.
  - Two sounds that have nothing to do with each other fade with equal power, two versions
    of the same sound linearly (`audio-transition` gets `.shape`).
  - The player reads the program's sounds, which must stay until they are no longer
    played. A temporary one does not compile.
- **18. `audio-transition`: `switcher<sections, channels>`** holds both effects inside:
  `play(filters)`, and a wish during a change waits, the last one winning. It is for
  whoever uses this library without `audio`.
  - The shape of the fade is a type parameter, `shape::linear` or `shape::equal_power`, of
    the switcher and of the `processor` below it. As a field of the `options` it would put
    a sine and a branch into every program that only fades straight.
- **19. `hold_back(73_Hz, {...})`** is the band of `audio-dynamics` as an effect. Its
  threshold counts a full-scale sine as 0 dB, as the compressor's does, and `.most` is the
  most that it turns down. `workspace<channels>` there, and
  `workspace<sections, channels>` in `audio-process`, replace the arrays for programs that
  stay below. A temporary one does not bind.
  - `holding::bass_notes()` and `holding::hiss()` are settings to begin with, and `config`
    there has the same two. Their numbers are proposals, for ears to judge.
  - `duck{.by = 12_dB}` turns the sound down while another one is heard: `process(block,
    voice)` gives the chain both, and `process(block)` does not compile there. It is a
    compressor that listens elsewhere, so it shares its code and its scale.
- **20. `contour::enhancer`** is the same four filters as `prepare`. Only the scale of the
  knobs and the level change: `{.bass_db = 5, .treble_db = 4, .hold = true}`, relative to
  1 kHz, which stays as loud as it was. It goes into a chain. `controls` stays. The sound
  itself is phase 13d's, for the owner's ears.
  - `bass_db` is what 60 Hz gets: -11.7 to +5.5 dB at every rate.
  - `treble_db` is what 16 kHz gets where the rate is above 32 kHz, and otherwise two
    fifths of the rate, but 16 kHz at most: just above 32 kHz, 16 kHz is next to half of
    the rate, where a digital filter has nothing left (-8 dB). The circuit gives less the
    higher the rate is: +0.5 to +2.5 dB at 10 kHz (measured at 4 kHz), +6.4 at 48 kHz and
    +4.1 at 192 kHz.
  - A knob beyond its range stands at its stop, as a real one does, since the rate may be
    a file's. `range(rate)` gives the two ranges for a program that draws the knobs.
  - `hold` is a band at 60 Hz with a q of 0.7, 3 to 1 above -25 dB, 6 dB at most. It is a
    first proposal for the owner's ears, and off unless it is asked for.
  - `contour_wav` keeps `prepare`. Its settings files hold the two resistances, a limit
    for each time constant of the band, and any number of bands behind the filters; the
    chain has none of them, so its output could not stay the same bit for bit.

### Part three: another sample rate, and a ceiling

What a program writes:

```cpp
auto song = wav::load("song.wav");                     // 44100 samples a second
apply(*song, to_rate(48_kHz), limiter{.ceiling = -1_dB});
wav::save("song48.wav", *song);

chain call{mono(8000), high_pass(300_Hz), to_rate(48_kHz)};   // a telephone, live
const auto [taken, given] = call.process(in, out);            // two blocks now, not one
```

- **21. A new component, `signal-resample`,** is the filter as a part of its own, for any
  signal: `resampler<channels>(from, to)`. It knows no sound, no chain and no file, and
  has two steps:
  - `process(in, out)` returns how many frames it has `taken` and `given`. It stops when
    either block is used up. After the last input, `end(out)` gives the rest, until it
    gives 0.
  - It says what it needs before it runs. `sizeof` is all its memory, the same for every
    two rates: 3.6 KB for stereo. The object is the caller's to place.
    `window_seconds()` is how far it looks ahead, 112 frames of the lower rate: 2.5 ms
    between 44,100 and 48,000. `needed(480)` is the exact number of input frames for the
    next 480 of output, which is what a sound card's callback asks.
- **22. The filter.** A sinc under a Kaiser window, 224 samples of the lower rate long.
  One table serves every ratio: 64 places between two samples, and a cubic curve between
  the places. It is a constant of 60 KB in a source file, so a program that does not
  convert does not link it, and nobody computes it at the start.
  - Going up, each output frame gathers 224 input frames. Going down, each input frame is
    spread over the 224 output frames that it touches. Both are the same sum. The second
    form keeps the memory and the reading order of the first, whatever the ratio.
  - What comes out, measured over ten pairs of rates from 250 to 192,000:

    | | |
    |---|---|
    | flat, to 0.000001 dB | up to 0.458 of the lower rate: 20.2 kHz at 44,100 |
    | what a full-scale sine leaves besides itself | -141 dB at most |
    | what the lower rate cannot hold and folds back | -143 dB at most |
    | between the two | the slope: a pitch from 20.2 to 22.05 kHz gets softer, and does not fold |

    The table and the weights are floats, and the sums are in `double`. The tests hold -130
    dB for both rows. 16 bits have their noise at -98 dB.
  - A frame's place is counted in whole numbers, so a day of sound does not drift and any
    pieces give the same bits. A rate is taken to a thousandth of a hertz. The two may
    differ by a factor of 256.
  - The output has the frames whose time lies within the input, and the first is at the
    time of the first: nothing is shifted.
- **23. `to_rate(48_kHz)`** is the effect, once in a chain and at any place in it. What
  comes after it runs at the new rate, and a refusal names that one.
  - Such a chain has `process(in, out)`, `end(out)` and `needed(frames)`. `process(block)`
    does not compile there, with a sentence that says why. Nor does `set_strength`: the
    sound as it came has another rate, and no mixture with it exists. Nor does `duck`
    beside it, whose other sound would have to come at one rate or the other.
  - It is a form of `chain` of its own, in `rate.hpp`: a chain of what comes before, the
    resampler, and a chain of what comes behind. So `chain.hpp` knows nothing of rates,
    and a program without `to_rate` links no table. Between the two chains a sample is a
    `float`, whose rounding is 144 dB below it.
  - `apply` changes `samples` and `rate` of the sound. This is the one effect for which it
    allocates, as the sound itself does. If there is no memory, the sound is as it was.
  - The same rate is no work at all, and gives the same bits.
- **24. `limiter{.ceiling = -1_dB, .release = 100ms}`** lets nothing over the ceiling, as
  `true_peak` counts it. It looks 1.5 ms ahead and turns the gain down in time, on a
  straight line, for all channels alike. The gain comes back 10 ms after the last peak.
  - **What it promises.** No sample is ever above the ceiling, by a last comparison. The
    curve between them is held as BS.1770 counts true peak. What `true_peak` finds
    afterwards was at most 0.005 dB above it from 44,100 samples a second on, and 0.03 dB
    at 10,000, on noise, clicks, bursts and drums. The tests hold 0.01 and 0.03. A reader
    with a longer filter finds up to 0.06 dB for sounds that end at 20 kHz. For noise up
    to half of the rate it finds up to 1.3 dB, as with any meter of this length. So
    `-1_dB` is the default, as the EBU and the streaming services ask.
  - **The 10 ms.** Without them the gain follows each wave of a bass. A tone of 50 Hz, 7
    dB too loud, had harmonics at -39 dB. With them it had none (-162 dB), and they cost
    no delay.
  - It belongs at the end of a chain, since a gain behind it raises what it has limited.
    Below a strength of 1 it promises nothing: the unlimited sound is in the mixture.
  - It needs 10 to 192 kHz, and refuses others.
- **25. A chain with a delay says it:** `delay()`, 0 for all effects but this one, whose
  delay is 1.5 ms and 16 frames. `set_strength` holds the unchanged sound back by as much,
  in memory that only such a chain has. `apply` takes the delay out again,
  and so does a chain with a `to_rate`, which reads ahead anyway.
- **26. The limiter's gain is a part too:** `signal_envelope::ahead`, from the peak of
  each frame to a gain that is down when the peak arrives. It keeps its sums in whole
  numbers, so they do not drift. The peak of each frame is `audio_meter::frame_peak`, with
  the filter of `true_peak`.
- **27. Who uses it.** `player` plays a sound of any rate: each voice has a resampler, and
  since the player has the whole sound, it is not later for it. That is the default, since
  the first file that somebody plays is at 44,100 on a card at 48,000, and a refusal is
  the worst first minute there is. A player that meets only its own rate is
  `player<2, same_rate>`: 440 bytes in place of 15 KB, and no table, which a footprint
  gate holds. `wav::load(path, {.rate = 48000})` does the same for a file.
  - Saving has no `.rate`. It would be a field that is read while the program runs, so
    every program that saves would link the 60 KB. `apply(song, to_rate(...))` before the
    `save` is one line.

What others do, by their documents, read on 2026-12-24. No code was read.

| | taken | not taken |
|---|---|---|
| libsamplerate | numbers for noise and bandwidth beside each quality: 97 dB, and 97, 90 or 80 % of the band | five converters to choose from, two of which fold |
| rubato (MIT or Apache-2.0) | `input_frames_next()`, the exact number for the next call; a delay that can be asked for | a type for each way to cut the blocks |
| soxr | any ratio, given once | 20 ms of delay from 44,100 to 48,000, by its README |

Alternatives:

- **A quality to choose.** 97 dB would take 128 samples in place of 224, about half the
  work. A stereo sound costs 0.5 to 0.8 % of a core with the 224, on this PC with other
  work running, and 2.2 to 2.7 % from 192 kHz. So there is one quality, and nobody has to
  know the difference. A processor without a floating-point unit is the reason to come
  back.
- **Fixed rows for each pair of rates.** 44,100 to 48,000 has 160 places, 143 KB, and a
  pair such as 44,100 to 47,999 has 47,999.
- **Gathering in both directions.** It needs 4,301 frames of memory from 192 to 10 kHz,
  and reads across the table. Measured: 8 to 37 % of a core.
- **The table inside the object.** 60 KB for each, or a pointer that the program has to
  look after, and 1.4 ms for making it.
- **A shorter delay by a filter that is not symmetrical.** It moves the pitches against
  each other in time.
- **A clipper in place of the limiter.** No delay, and distortion on every peak.
- **Two sound cards whose clocks differ**, a ratio that changes while it runs. It is the
  same filter with a moving place, and waits for a driver that needs it.

Side by side: an empty sound gives none. One frame gives the frames that lie in its time.
A NaN is silence, and counted. A block of one frame gives the same bits as any other. A
file that is cut off is `wav`'s to say, and what there was is converted.

### The audio thread

A sound card asks for a block and waits for no one. What may be called there:

| | on the audio thread | allocates | throws | work |
|---|---|---|---|---|
| `chain.process`, `player.fill`, `loudness.process`, `true_peak.process`, `follow` | yes | no | no | a fixed amount for each frame, and twice a filter's while it is changed |
| `process(in, out)`, `end` and `needed` of a `resampler`, or of a chain with a `to_rate` | yes | no | no | a fixed amount for each frame that goes in and that comes out |
| `chain.set`, `set_strength`, `player.play`, `fade_to`, `stop` | yes | no | no | that of one filter's design; for `contour::enhancer` up to 144 trials by a formula besides, about 0.01 ms on a desktop computer |
| `loudness.momentary`, `integrated` | yes | no | no | up to 300, and 1,000 additions |
| making a chain, a player or a meter | before | no | `invalid_argument` | one design for each filter |
| `chain_for` | before | no | no, a value | the same |
| `apply(sound, ...)`, `loudness_of`, `true_peak_of` | no | only `apply` with a `to_rate`: the new samples | no, a value | the whole sound |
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
| filters, effects, chains, players, meters | inside the object, and `sizeof` tells how much. A `loudness` is 26 KB, and 18 KB without the rates above 48 kHz | the same |
| a chain made by `chain_for` | room for 8 channels | `mono(rate)`, `stereo(rate)`, `layout<N>`: room for so many |
| `load`, `sound`, `to_bytes` | a `std::vector`, which grows with what was read and not with what the header claims | `wav::input<Source>`, with a block of the program's |
| `player` | the program's sounds | the same |

### Side by side

| | a file | a chain | a meter | the player |
|---|---|---|---|---|
| an empty sound | loads and saves | does nothing | no loudness, a peak of -120 dB | has ended at once |
| mono or stereo | as in the file | both the same; `chain_for` and `apply` take the form from the sound | one channel has 3 dB less than the same in two, as the standard says | mono goes to every loudspeaker; stereo to a mono player is refused |
| another sample rate | as in the file, or the one that `load` is told | made for it, and `to_rate` changes it | made for it | played as it should sound; with `same_rate` refused: "this sound has another sample rate than the player" |
| a block of one sample | the same | the same bits | the same numbers | the same bits |
| a NaN | silence, and counted; `save` counts too | silence, and counted | silence, and counted | silence, and counted |
| too loud | floats keep it; 8 to 32 bits cut it and count | goes on, since a later effect may turn it down; a `limiter` holds it | shown, over 0 dB | goes on |
| a file cut off | `load` refuses: "the file ends too early". `each_block` gives what is there, and then says so. `save` completes the output, and says so | | | |
| more than 8 channels | loads | `chain_for` and `apply` refuse, with a value. `layout<N>` has the room | more than two need a layout that is named | refused |
| a pitch over half the rate | | `chain_for` and `apply` refuse, and name the effect; the constructor throws; `set` refuses and the old one stays | | |
| over 4 GiB | `save` and `write` refuse before the first byte that does not fit | | | |

### Not now

| | what it would take | who decides |
|---|---|---|
| true peak as a longer filter reads it | more taps in `audio-meter`, for up to 1.3 dB in noise up to half of the rate | the lead |
| RF64, for files over 4 GiB | a second form of the header, fuzzed | the lead, when someone records for so long |
| echo and reverb | memory of the caller's in a chain | the lead |
| music from the disk while it plays | a source that gives blocks, and a thread or the executor behind it | the lead, with a sound card's driver |
| title and artist of a file | keeping the blocks that `wav` passes over | the lead |

### The cut

Part one is items 1 to 13, part two 14 to 20, part three 21 to 27, each with its gates,
guides and examples.
Part one alone is worth having: it is (a) to (c) of the batch for files and effects, and
the chain. If part two has to be cut, item 18 goes first, and 20 last: Contour is the one
library here that the owner described.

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
EBU allows, and item 13's 20 ms and seven time constants when a change is heard, or when a
knob is too slow for someone.

Four choices are defaults that a listener may want otherwise, and go to the owner as such:
32-bit floats on saving, the times of a change, a compressor that looks at peaks, and
equal power between unlike sounds.

## Evidence

Items 1 to 13 are built, with these tests (2026-12-24):

- **Filters:** the response of each against the analog formula in `long double` at 8 to
  192 kHz, and the sound of a sine against `response_db`. No comparison with a C library.
- **Compressor:** the curve on sines, and attack and release at 63 %.
- **Dither:** the mean and the power of the noise, and a sound of 16 bits that comes back
  with the same bits.
- **Changes:** `set` against a filter that had been running all along, on hum at 50 Hz, on
  a bass of 30 and 41 Hz and on a constant offset, within a thousandth of the sound's
  peak. The largest step between two samples while filters, gains, a compressor and the
  strength change, against that of the sound itself.
- **Files:** each file cut at every byte, a sink that fails at every write, and a full
  disk.
- **Any input:** three fuzz targets, two and three minutes each
  (`tools/fuzz/campaigns.md`). The chain's found one defect: a filter with a q of 1e-9
  never settles, its time came out as minus infinity, and it was heard at once.
- **Size:** the DSP parts link without a heap on the two 32-bit presets. `hello_web` does
  not change by a byte (linux-clang). `contour_wav` has 272 bytes of code more, 145 of
  them in `reader::feed`, for the two kinds of file.
- **Work:** 10 ms of stereo through a high-pass, a peak, a compressor and a gain are
  114,651 instructions (Clang), 112,413 on silence, 113,677 on a tail that dies away,
  121,053 on samples that are no numbers, and 194,526 while a filter is changed. A
  processor's time for the tail is that of the noise too, on a loaded machine; a number
  for the README waits for a quiet one.

Items 14 to 20 are built, with these (2026-12-24):

- **Loudness:** signals 1 to 6 and 9 to 14 of EBU Tech 3341 (November 2023), within 0.1
  LUFS, and 15 to 23 for the peak, within +0.2 and -0.4 dB. All are made by the test, and
  one of them at 44.1 kHz too. 7 and 8 are recordings that have to be fetched, and are
  left out, which the README says. The filters at 48 kHz against the tables of BS.1770-6.
  The recordings of ITU-R BS.2217, which test a meter for conformance, were not tried.
- **The player:** the largest step between two samples during `fade_to`, against that of
  the sound itself, with the presses at every place of a fade; and the powers of two
  unlike sounds, which add up.
- **`switcher`:** a wish at every place of a change, in blocks of any size, and the
  squares of the two weights, which add up to 1.
- **`hold_back`:** its threshold on a full-scale sine against the compressor's, the same
  bits for blocks of any size, and a change at any place of the sound.
- **`enhancer`:** tones of 60 Hz, 1 kHz and the treble's pitch against what the knobs say,
  over both ranges at ten rates from 10 to 192 kHz.
- **Any input:** three more fuzz targets, two minutes each, clean.
- **Size:** `hello_web` does not change by a byte, and `contour_wav` has 32 bytes of code
  less (linux-clang). The calls compile without a heap on the two 32-bit presets.

Items 21 to 27 are built, with these (2026-12-24):

- **The resampler:** its frames against the filter's formula in `long double`, tones at
  ten pairs of rates by their spectrum, and the same bits for pieces of any size.
- **`to_rate`:** tones through a chain from four rates to four others against the tone at
  the new rate, to 1e-6; `needed` against a block that is one frame short; and a sound for
  whose new samples there is no memory, which stays as it was.
- **The limiter:** six sounds at five rates, by `true_peak`. A bass 7 dB too loud has no
  harmonic above -110 dB.
- **The player:** a sound of another rate has the bits that `apply` gives.
- **What must not compile** does not, in eight programs, each with its sentence.

How a changed filter settles was measured before item 13 was fixed (2026-12-24, 48 kHz, a
fade of 20 ms, the worst of 24 moments). The number is the difference from the same filter
running all along, in dB relative to the sound's peak:

| from and to | time constant | sound | cold | carried state | unheard run of 7, cold | the same, carried |
|---|---|---|---|---|---|---|
| notch 60 to 50 Hz, q 10 | 64 ms | 50 Hz | -2.7 | -3.0 | -63.5 | -63.8 |
| notch at 50 Hz, q 5 to 10 | 64 ms | 50 Hz | -2.7 | -230 | -63.5 | -234 |
| flat to a high-pass at 20 Hz | 11 ms | 30 Hz | -17.5 | -6.8 | -77.3 | -67.6 |
| high-pass 60 to 50 Hz, order 8 | 16 ms | 50 Hz | -5.7 | -9.2 | -65.5 | -69.0 |
| peak at 60 Hz, q 5, 0 to 12 dB | 53 ms | 50 Hz | -3.9 | -6.1 | -65.1 | -66.5 |

Eleven changes and four sounds were tried. The worst with the unheard run was -63.5, cold
and carried alike, so the state is not carried: that would be work for every frame.

The unit types were tried before this was written: as plain structs they took
`gain{0.5}` for half a decibel, on both compilers. With `explicit` constructors neither
takes it, nor one unit for another.

Sources, read on 2026-12-24: ITU-R BS.1770-6 (December 2026), and its predecessors -5
(November 2023) and -4 (October 2015), whose filters and gates are the same; EBU Tech 3341
(November 2023); the documents of
[JUCE](https://juce.com/tutorials/tutorial_dsp_introduction),
[miniaudio](https://miniaud.io/docs/manual/index.html),
[libsndfile](https://libsndfile.github.io/libsndfile/api.html) with its
[commands](https://libsndfile.github.io/libsndfile/command.html),
[FAUST](https://faustlibraries.grame.fr/libs/compressors/) and
[SoX](https://man.archlinux.org/man/sox.1), the last by a search's excerpts only; the
licence files of JUCE, miniaudio and libsndfile in their repositories.
