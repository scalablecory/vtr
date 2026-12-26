# contour: more bass and more shine, with two knobs

Small speakers and quiet rooms take the bottom and the top from music. Contour puts them
back, as the enhancers in car stereos and headphone amplifiers do: a warm hill in the
bass, a rise at the very top, and the middle, where the voices are, left as it is. If the
bass gets too much, it can hold itself back.

![What Contour does at each pitch: 5 dB more bass and 4 dB more at the very top, and the
ways the two knobs go](examples/contour_picture.svg)

**For the music on your own computer, look at
[Equalizer APO](https://sourceforge.net/projects/equalizerapo/) or
[EasyEffects](https://github.com/wwmm/easyeffects) first:** they change whatever plays, on
Windows and on Linux, with windows and knobs. Contour is for a program of your own, a
player or a small box with a loudspeaker: two lines of code, headers alone, and it runs on
a board without an operating system too.

What its two knobs should sound like in the end is not settled yet, and neither are the
parts of the circuit behind them. The numbers on this page are measured; whether you like
them, your ears say.

## A first program

A recording in, a better one out.

<!-- example: examples/contour_first.cpp -->
```cpp
// The band made better: 5 dB of bass, 4 of treble, and the bass held back where it is loud.
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

int main() {
  auto band = vtr::wav::load("band.wav");
  if (!band) {
    std::printf("band.wav: %s\n", describe(band.error()));
    return 1;
  }
  const auto better =
      vtr::audio::apply(*band, vtr::contour::enhancer{.bass_db = 5, .treble_db = 4, .hold = true});
  if (!better) {
    std::printf("band.wav: %s\n", describe(better.error()));
    return 1;
  }
  if (const auto saved = vtr::wav::save("better.wav", *band); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
}
```

Run on three tones, first with a soft bass and then with a loud one, and on a telephone
call:

<!-- output: examples/contour_first.out -->
```text
a soft bass:
  60 Hz +5.0, 1000 Hz +0.0, 16000 Hz +4.0 dB
a loud bass:
  60 Hz -1.0, 1000 Hz +0.0, 16000 Hz +4.0 dB
8000 samples a second:
  band.wav: the contour enhancer needs 10000 to 192000 samples a second, and this sound has 8000
```

The 5 and the 4 are decibels at 60 Hz and at 16 kHz, against the middle at 1 kHz, which
stays as loud as it was. `hold` lets the bass be more only while it is soft: loud music has
enough of it. The enhancer is an effect of [`audio`](../audio/USAGE.md) like its own, so
filters, a gain and your own effects go before it and after it.

What gets louder can go above full scale. `better.wav` holds floats, which can; for the
rest, leave some room, or put an `audio::gain` behind it.

Link `vtr::contour`, and `vtr::wav` for the files. (`examples/contour_picture.cpp` draws
the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Hear what it does

This writes `contour.wav`: a drum, a bass, a chord and a cymbal, four seconds as they are,
and then with three settings, each changed while the band plays. Listen over headphones.

<!-- example: examples/contour_listen.cpp#settings -->
```cpp
const struct {
  const char* name;
  double strength;
  enhancer setting;
} parts[]{{"as it is", 0, {}},
          {"a little", 1, {.bass_db = 3, .treble_db = 2}},
          {"a lot", 1, {.bass_db = 5.5, .treble_db = 6}},
          {"a lot, and held", 1, {.bass_db = 5.5, .treble_db = 6, .hold = true}}};
```

<!-- example: examples/contour_listen.cpp#change -->
```cpp
vtr::audio::chain contour{vtr::audio::mono(rate), enhancer{}};
for (int n = 0; const auto& [name, strength, setting] : parts) {
  contour.set_strength(strength);
  if (!contour.set(setting))
    return 1;
  const auto now = std::span(sound).subspan(n * part, part);
  contour.process(now);
  std::printf("%2d s: %-16s the highest peak is %.2f\n", 4 * n++, name,
              std::fabs(std::ranges::max(now, {}, [](float x) { return std::fabs(x); })));
}
```

<!-- output: examples/contour_listen.out -->
```text
contour_listen:
   0 s: as it is         the highest peak is 0.50
   4 s: a little         the highest peak is 0.66
   8 s: a lot            the highest peak is 0.71
  12 s: a lot, and held  the highest peak is 0.66
  contour.wav has 3072058 bytes
contour_listen song.wav 4:
   0.0 s: as it is           -9.7 LUFS, turned by -2.4 dB
  10.5 s: a little           -9.7 LUFS, turned by -4.7 dB
  21.0 s: a lot              -9.7 LUFS, turned by -6.8 dB
  31.5 s: a lot, and held    -9.7 LUFS, turned by -2.1 dB
  contour.wav has 14817658 bytes
contour_listen song.wav 60:
  song.wav: the sound is too quiet or too short to have a loudness
contour_listen none.wav:
  none.wav: there is no such file
```

Better still, hear it with a song that you know. `contour_listen song.wav 60` takes ten
seconds of your file from 1:00 on, and makes the four versions equally loud before you
compare them. Otherwise the louder one seems the better one. In
[`audio`](../audio/USAGE.md), `loudness_of` measures that and `gain` corrects it.

`set` turns the knobs without a click, and `set_strength` goes from the plain sound to all
of the effect, evenly from 0 to 1. Both may be called where the sound card calls: they
allocate nothing and do not wait. A turn costs about a hundredth of a millisecond on a
desktop computer, as much as playing five to ten milliseconds of sound. So turn once for
each block, however short it is, and not for each sample.

## Draw the two knobs

How far a knob goes depends on the sample rate, and `range` says it: `knobs->bass_db.least`
and `.most`, and the same for the treble.

<!-- example: examples/contour_knobs.cpp#range -->
```cpp
for (const int rate : {16000, 44100, 48000, 96000})
  if (const auto knobs = contour::range(rate))
    std::printf("%5d Hz: bass %+5.1f to %+.1f dB, treble %+.1f to %+.1f dB\n", rate,
                knobs->bass_db.least, knobs->bass_db.most, knobs->treble_db.least,
                knobs->treble_db.most);
```

Then, for some settings at 48000, how much louder each pitch comes out than 1 kHz, in dB:

<!-- output: examples/contour_knobs.out -->
```text
16000 Hz: bass -11.7 to +5.5 dB, treble +0.5 to +4.0 dB
44100 Hz: bass -11.7 to +5.5 dB, treble +0.5 to +7.2 dB
48000 Hz: bass -11.7 to +5.5 dB, treble +0.5 to +6.4 dB
96000 Hz: bass -11.7 to +5.5 dB, treble +0.5 to +4.4 dB

bass treble   30 Hz  60 Hz 120 Hz 400 Hz  1 kHz  3 kHz  8 kHz 16 kHz
 -10      0   -14.6  -10.0   -7.1   -2.2   +0.0   +0.9   +1.1   +1.1
  -5      0    -9.3   -5.0   -2.7   -0.6   +0.0   +0.5   +0.6   +0.7
   0      0    -3.6   +0.0   +0.8   +0.0   +0.0   +0.4   +0.5   +0.5
   3      0    +0.6   +3.0   +2.3   +0.2   +0.0   +0.3   +0.5   +0.5
   5      0    +4.4   +5.0   +3.0   +0.2   +0.0   +0.3   +0.5   +0.5
   0      2    -3.7   +0.0   +0.8   +0.1   +0.0   +0.6   +1.7   +2.0
   0      4    -3.7   +0.0   +0.9   +0.1   +0.0   +0.4   +2.2   +4.0
   0      6    -3.7   +0.0   +0.9   +0.2   +0.0   +0.2   +1.9   +6.0
   5      4    +4.2   +5.0   +3.1   +0.4   +0.0   +0.4   +2.2   +4.0
```

What makes it more than a boost is what happens as you turn. An ordinary boost,
`peak(60_Hz, 5_dB)`, stands at its pitch and grows. Contour's bass is a hill whose top
slides deeper as it grows, from 114 Hz where 60 Hz gets nothing down to 43 Hz at the most:

- From 0 to 5 dB at 60 Hz, 30 Hz rises by 7.9 dB. The ordinary boost gives it 2.4, and a
  bass knob of the common kind, `low_shelf(100_Hz, ...)`, 5.6.
- At 0 the deepest bass is taken away, 7 dB at 20 Hz, so a part of that rise is it coming
  back.
- At one setting, left alone, it is close to the ordinary boost: less than 1 dB apart from
  60 Hz to 1 kHz. And the shelf gives more at the very bottom: with 5 dB at 60 Hz it gives
  20 Hz 5.7 dB, and Contour 2.1.
- The deepest notes come later than the rest: 30 Hz by 5.2 ms, where the ordinary boost
  has it 0.1 ms early. From 60 Hz up the two are alike. It does not come from the knob: at
  0 dB it is 5.0 ms. The patent says that such a shift makes music sound louder and more
  spacious; nobody has tested that here.
- More treble begins higher and rises more steeply.
- The voices stay: whatever is turned, 1000 Hz comes out as loud as it went in.

To draw the curve, `filters_for` in `<vtr/contour/enhancer.hpp>` gives the four filters of
an `enhancer`, and `response_db` of [`filter-design`](../filter-design/USAGE.md) says what
they do to a pitch.

A knob that is turned further than it goes stands at its end. The bass can be cut deeper
than it can be raised, and the treble has only a rise: at its least it is half a decibel up.

## Hold the bass back when it is loud

What becomes of a deep tone, from soft to as loud as it gets, with `.bass_db = 5` and
`hold` off and on:

<!-- output: examples/contour_hold.out -->
```text
the bass   more bass   and held
  -40 dB     +5.0 dB    +5.0 dB
  -30 dB     +5.0 dB    +4.5 dB
  -20 dB     +5.0 dB    -1.0 dB
  -10 dB     +5.0 dB    -1.0 dB
    0 dB     +5.0 dB    -1.0 dB
```

Up to about -30 dB the bass is raised, and from -20 dB on it is even a decibel softer than
it came. It comes back in about a tenth of a second, and the first moment of a drum's
stroke is held back less than the boom after it. A display that shows this asks the chain
now and then: `sound.turned<vtr::contour::enhancer>()` is how far the bass is down, 0 dB
or less.

Without `hold` Contour is a filter: it adds no tone that was not there, and does not make
soft and loud more alike. `hold` is this library's own addition and not the patent's: loud
music has bass enough, and no filter that stands still can know.

These numbers are a first proposal. For others, leave `hold` off and put a
[`hold_back`](../audio-dynamics/USAGE.md) of your own behind the enhancer, or two: one for
the deep bass and one for the body above it.

<!-- example: examples/contour_two.cpp#two -->
```cpp
audio::chain sound{audio::stereo(48000), vtr::contour::enhancer{.bass_db = 5},
                   audio::hold_back(60_Hz, {.threshold = -20_dB, .ratio = 3}),
                   audio::hold_back(240_Hz, {.threshold = -20_dB, .ratio = 3})};
```

The second one held less, while the music plays:

<!-- example: examples/contour_two.cpp#knob -->
```cpp
play("both held");
if (!sound.set<2>(audio::hold_back(240_Hz, {.threshold = -20_dB, .ratio = 1.5})))
  return 1;
play("the body less");
```

<!-- output: examples/contour_two.out -->
```text
both held       60 Hz -15.0 dB, 240 Hz -15.9 dB
the body less   60 Hz -14.8 dB, 240 Hz -11.6 dB
```

## Take only the filters

A small board may have no room for a chain. Its 2448 bytes for stereo hold two sets of
filters and a band, so that knobs can turn. `prepare` in `<vtr/contour/model.hpp>` gives the
four filters alone, and a cascade of [`audio-process`](../audio-process/USAGE.md) runs them:

<!-- example: examples/contour_parts.cpp#parts -->
```cpp
const auto knobs = vtr::contour::knobs_for(rate, 5, 4); // dB of bass, of treble
if (!knobs)
  return 1;
const auto filters = vtr::contour::prepare(rate, *knobs);
if (!filters)
  return 1;

process::cascade contour;
process::workspace<4, 2> memory; // four filters, in stereo
// All of the effect, and 10 times as loud: the filters take 20 dB away.
if (!contour.bind(*filters, 2, memory, 1, 10))
  return 1;
```

<!-- output: examples/contour_parts.out -->
```text
knobs at 0.1094 and 0.1383: 60 Hz is 4.9 dB louder
```

Here you see the circuit that Contour copies. Its knobs are resistances from 0 to 1: `bass`
has done most of its work by 0.1, `treble` goes *down*, and all of it comes out 20 dB
softer, which the 10 makes up for. `knobs_for` finds the two resistances for decibels.

## When it goes wrong

`chain_for` and `apply` answer with a sentence, and `chain` throws for a form that you wrote
yourself, as `audio`'s guide shows.

<!-- example: examples/contour_refused.cpp#settings -->
```cpp
show("music from a disc", audio::chain_for(disc, enhancer{}));
show("100 dB of bass", audio::chain_for(disc, enhancer{.bass_db = 100})); // at its stop
show("no number", audio::chain_for(disc, enhancer{.bass_db = NAN}));
show("a telephone", audio::chain_for(phone, enhancer{}));
```

<!-- output: examples/contour_refused.out -->
```text
music from a disc: fine
100 dB of bass: fine
no number: the contour enhancer has a setting that is out of its range
a telephone: the contour enhancer needs 10000 to 192000 samples a second, and this sound has 8000
```

At fewer than 10000 samples a second there is no treble to raise. A sample that is no number
becomes silence, and `process` counts it.

## Testing your program

The same settings give the same sound, in blocks of any size. Send three tones through your
program, one of 60 Hz, one of 1 kHz and one of 16 kHz, as the first program's test does, and
compare how loud they come out: that finds knobs that are swapped. Silence must stay
silence.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Two knobs in decibels, in one line, while the music plays or for a whole file. The circuit
is from a patent of Paul G. Berg, now expired, which was behind DigiZoid's ZO headphone
amplifiers ([its application](https://patents.google.com/patent/US20090290728A1/en) draws
it). It names no values for the parts, so they are assumed: this is no copy of a product.
How the two knobs should sound is a question for ears, and it is open.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `{"a lot, and held", 1, {.bass_db = 5.5, .treble_db = 6, .hold = true}}};` breaks 4: the
  threshold is fixed, so a softly recorded song is raised where a loud one is held. Wanted:
  a `hold` that knows how loud the song is.
- Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
