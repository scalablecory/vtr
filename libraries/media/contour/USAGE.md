# contour: deep bass, and voices as they were

Turn up the bass of a song, and two things go wrong. The boom at 100 Hz grows while the
deepest notes stay weak, and the voices get muddy. Contour raises the bass as a hill whose
top slides down to deeper notes as it grows, and the voices come out as loud as they went
in.

![How much louder Contour makes each pitch: five places of its bass knob, whose top moves
from 68 Hz down to 23 Hz as it rises to 15 dB, and its treble knob, which rises as
high at the other end](examples/contour_picture.svg)

The idea is Paul G. Berg's. It was sold as SmartVektor, in the ZO, a small headphone
amplifier of his company DigiZoid with one knob for it. Contour is inspired by that
amplifier: its bass follows the curves that were measured on one, a ZO2.

**For the music on your own computer, look at
[Equalizer APO](https://sourceforge.net/projects/equalizerapo/) or
[EasyEffects](https://github.com/wwmm/easyeffects) first:** they change whatever plays, on
Windows and on Linux, with windows and knobs. Contour is for a program of your own, a
player or a small box with a loudspeaker: one line of code, headers alone, and it runs on
a board without an operating system too.

## A first program

A recording in, one with a lot more bass out.

<!-- example: examples/contour_first.cpp -->
```cpp
// The band with a lot more bass, turned down first so that nothing goes over full scale.
#include <cstdio>
#include <vtr/audio/room.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/wav/file.hpp>

int main() {
  auto band = vtr::wav::load("band.wav");
  if (!band) {
    std::printf("band.wav: %s\n", describe(band.error()));
    return 1;
  }
  const auto better = vtr::audio::apply(*band, vtr::audio::with_room(vtr::contour::orange));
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

Run on three tones, the deepest of them almost at full scale, and on a telephone call:

<!-- output: examples/contour_first.out -->
```text
48000 samples a second:
  30 Hz +0.0, 1000 Hz -12.0, 10000 Hz -12.4 dB
  the highest sample is 0.93
8000 samples a second:
  band.wav: the contour enhancer needs 10000 to 192000 samples a second, and this sound has 8000
```

`orange` is one of three settings with a name: `yellow`, `orange` and `red`, from a clear
boost to all there is. They are the colors that the amplifier's lamp has for them.

**More bass needs room.** Loud music fills the whole scale already, and 12 dB more is four
times as high: played as it is, it would crackle. So `with_room` turns the music down
first, and then the bass comes out as loud as it went in and the rest 12 dB softer. Turn
up your amplifier for that. 12 dB is what the loudest pitch needs, and most songs need
less: [`audio`'s guide](../audio/USAGE.md#turn-the-bass-up-and-nothing-crackles) shows how
one recording, or a player that goes on for hours, leaves only as much as its music needs.

The enhancer is an effect of [`audio`](../audio/USAGE.md) like its own, so filters, a gain
and your own effects go before it and after it. Link `vtr::contour`, and `vtr::wav` for
the files. (`examples/contour_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Hear what it does

This writes `contour.wav`: a drum, a bass, a chord and a cymbal, four seconds as they are,
and then with each of the three settings, turned while the band plays. Listen over
headphones: small loudspeakers have no notes this deep.

<!-- example: examples/contour_listen.cpp#settings -->
```cpp
const struct {
  const char* name;
  contour::enhancer setting;
} parts[]{{"as it is", {.bass = 0}},
          {"yellow", contour::yellow},
          {"orange", contour::orange},
          {"red", contour::red}};
```

<!-- example: examples/contour_listen.cpp#change -->
```cpp
// Turned down once, for the strongest of them, so that the voices stay equally loud.
vtr::audio::chain runs{vtr::audio::mono(rate), vtr::audio::gain(-room(contour::red)),
                       contour::enhancer{.bass = 0}};
for (int n = 0; const auto& [name, setting] : parts) {
  if (!runs.set(setting))
    return 1;
  const auto now = std::span(sound).subspan(n * part, part);
  runs.process(now);
  std::printf("%2d s: %-9s the highest peak is %.2f\n", 4 * n++, name,
              std::fabs(std::ranges::max(now, {}, [](float x) { return std::fabs(x); })));
}
```

<!-- output: examples/contour_listen.out -->
```text
contour_listen:
   0 s: as it is  the highest peak is 0.09
   4 s: yellow    the highest peak is 0.13
   8 s: orange    the highest peak is 0.15
  12 s: red       the highest peak is 0.17
  contour.wav has 3072058 bytes
contour_listen song.wav 4:
   0.0 s: as it is    -7.4 LUFS, turned by -0.1 dB
  10.5 s: yellow      -7.4 LUFS, turned by -7.0 dB
  21.0 s: orange      -7.4 LUFS, turned by -9.3 dB
  31.5 s: red         -7.4 LUFS, turned by -10.7 dB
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

`set` turns the knobs without a click, and may be called where the sound card calls: it
allocates nothing and does not wait.

## Turn the knob, and draw it

`bass` goes from 0, where the sound comes out as it went in, to 1, which is `red`.
`yellow` is 0.6 and `orange` 0.8. A program that draws the curve asks for it:

<!-- example: examples/contour_knobs.cpp#curve -->
```cpp
const auto filters = contour::prepare(48000, {.bass = bass}); // for 48000 samples a second
if (!filters)
  return 1;
const auto louder_by = [&](double hz) {
  return vtr::filter_design::response_db(std::span(*filters), 48000, hz);
};
```

How much louder each pitch comes out, in dB, and the room that each place of the knob
needs:

<!-- output: examples/contour_knobs.out -->
```text
bass    20 Hz  30 Hz  60 Hz 120 Hz 200 Hz 400 Hz  1 kHz 10 kHz   room
 0.0     +0.0   +0.0   +0.0   +0.0   +0.0   +0.0   +0.0   +0.0    0.0
 0.1     -0.3   +0.6   +1.1   +1.1   +0.8   +0.3   +0.0   -0.1    1.2
 0.2     +0.8   +1.7   +2.2   +2.0   +1.5   +0.6   +0.0   -0.2    2.2
 0.4     +4.0   +4.8   +5.1   +4.2   +2.9   +1.1   +0.0   -0.3    5.1
 0.6     +7.8   +8.5   +8.2   +6.1   +3.9   +1.4   +0.0   -0.3    8.6
 0.8    +11.6  +12.0  +10.7   +7.3   +4.4   +1.5   +0.0   -0.4   12.0
 1.0    +14.8  +14.7  +12.1   +7.8   +4.6   +1.5   +0.0   -0.4   14.9
```

- **It slides.** An ordinary boost, `peak(60_Hz, 10.7_dB)`, stands at its pitch and grows.
  Set as high as `orange` at 60 Hz, it gives 30 Hz 6.9 dB less, and 20 Hz 9 dB less. Lines
  of the table that lie one below the other show the top moving to the left.
- **The voices stay.** 1000 Hz comes out as loud as it went in, wherever the knobs are.
- **The deepest notes come a little later.** With `red`, 30 Hz comes 4.6 ms after the
  voices, and 60 Hz 1.4 ms. It is what the circuit does to them, and part of how it
  sounds.

`treble` is the second knob, from 0 to 1. At 0 it is not there at all. At 1 it is as
strong as the bass: 15 dB at 17,000 Hz, where many people hear little, 8 dB at 10,000 Hz
and 3 dB at 5000 Hz. Try 0.3 first, which adds 4.5 dB around 9000 Hz. Its strength is our
own choice; the amplifier that was measured has no such knob. `room` counts it too.

A chain's `set_strength` is something else: it mixes the plain sound in. Half the strength
of `red` is not `orange`, since its hill gets lower without sliding back up. To have less
bass, turn `bass`.

## Let the knob move with each blow

A bass that stands still gets a little dull. `moving`, in `<vtr/contour/moving.hpp>`, is
the same effect with a third knob, `movement`: the bass knob turns itself further with
each blow of a drum or a bass, and comes back.

<!-- example: examples/contour_movement.cpp#chain -->
```cpp
namespace contour = vtr::contour;
const contour::moving rings{.bass = 0.8, .movement = 1};
vtr::audio::chain sound{vtr::audio::mono(rate),
                        vtr::audio::gain(-contour::room_for_any_movement(rings)), rings};
```

- **1, as it rings:** the blow starts where `bass` stands, and what rings after it gets
  deeper.
- **-1, as it hits:** the blow itself is deepest, and then it closes up.
- **0:** the knob stands still, and the sound is that of `enhancer` to the last bit.

All between is possible, and it turns like the others while the music plays:

<!-- example: examples/contour_movement.cpp#turn -->
```cpp
if (!sound.set(contour::moving{.bass = 0.8, .movement = -1})) // as it hits
  return 1;
```

Where the bass knob is after a blow of a drum, with `bass` at 0.8, and the room for it:

<!-- output: examples/contour_movement.out -->
```text
after a blow   50 ms  100 ms  200 ms  300 ms  400 ms
 1.0            0.80    0.87    1.17    1.46    1.50
 0.5            0.80    0.83    0.99    1.13    1.15
 0.0            0.80    0.80    0.80    0.80    0.80
-0.5            1.12    1.12    0.88    0.80    0.80
-1.0            1.45    1.43    0.97    0.80    0.80

room           yellow  orange  red
still             8.6    12.0  14.9
half, rings      14.3    16.5  17.3
half, hits       14.8    17.0  17.8
any movement     18.6    19.5  19.5
```

**Which room?** `room(setting)` is for a setting that stays. When somebody turns
`movement` while they listen, take `room_for_any_movement`: the voices then stay as loud
wherever it stands, and only the bass is compared.

`orange` or less moves the most. At `red` the knob is near its end already: 30 Hz gets 2.5
dB more there, 5.2 with `orange` and 8.2 with `yellow`. Without bass nothing moves.

A program that draws the curve while the music plays runs the filter itself, a
`movement_filter`, and asks for its `place()`; `moved_to` makes the curve of it.

## Hold the bass back when it is loud

`enhancer` does the same to soft music and to loud. When the bass of a loud song is too
much, a [`hold_back`](../audio-dynamics/USAGE.md) behind the enhancer turns it down while
it is loud, or two: one for the deep bass and one for the body above it.

<!-- example: examples/contour_two.cpp#two -->
```cpp
audio::chain sound{audio::stereo(48000), vtr::contour::yellow,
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
both held       60 Hz -13.9 dB, 240 Hz -15.2 dB
the body less   60 Hz -13.8 dB, 240 Hz -10.3 dB
```

## Take only the filters

A small board may have no room for a chain, which keeps two sets of filters so that knobs
can turn. `prepare` in `<vtr/contour/model.hpp>` gives the three filters alone, and a
cascade of [`audio-process`](../audio-process/USAGE.md) runs them:

<!-- example: examples/contour_parts.cpp#parts -->
```cpp
const auto filters = vtr::contour::prepare(rate, {.bass = 0.8});
if (!filters)
  return 1;

process::cascade contour;
process::workspace<3, 2> memory; // three filters, in stereo
if (!contour.bind(*filters, 2, memory))
  return 1;
```

<!-- output: examples/contour_parts.out -->
```text
60 Hz is 10.7 dB louder
```

## When it goes wrong

`chain_for` and `apply` answer with a sentence, and `chain` throws for a form that you wrote
yourself, as `audio`'s guide shows.

<!-- example: examples/contour_refused.cpp#settings -->
```cpp
show("music from a disc", audio::chain_for(disc, enhancer{}));
show("a knob at 7", audio::chain_for(disc, enhancer{.bass = 7})); // it stands at 1
show("no number", audio::chain_for(disc, enhancer{.bass = NAN}));
show("a telephone", audio::chain_for(phone, enhancer{}));
```

<!-- output: examples/contour_refused.out -->
```text
music from a disc: fine
a knob at 7: fine
no number: the contour enhancer has a setting that is out of its range
a telephone: the contour enhancer needs 10000 to 192000 samples a second, and this sound has 8000
```

A knob that is turned too far stands at its stop, as a real one does. A sample that is no
number becomes silence, and `process` counts it.

If it crackles, the room is missing. A steady tone needs `room` at most. A sound made to
be the worst one can need 5 dB more, or 9 with both knobs at 1; of two loud songs, the one
that went highest over full scale did so by 12.7 dB with `red`, whose room is 14.9 dB.

## Testing your program

The same settings give the same sound, in blocks of any size. Send two tones through your
program, one of 30 Hz and one of 1 kHz, as the first program's test does, and compare how
loud they come out: with `orange` they are 12 dB apart. Silence must stay silence.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

One word gives a setting, and one knob goes through all of them, while the music plays or
for a whole file. The bass has the frequency response that was measured on one ZO2 2.3,
within 0.2 dB from 15 Hz to 20 kHz. That is not the amplifier's whole sound: nobody has
measured here how it distorts, or whether it treats loud music unlike soft. The circuit is
from [the application of the
patent](https://patents.google.com/patent/US20090290728A1/en), now expired.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::audio::apply(*band, vtr::audio::with_room(vtr::contour::orange));` breaks 3: the
  room is for the worst tone, so most recordings get softer than they must. `needed_by`
  finds what this one needs, as a step of its own. Wanted: one call for both.
- Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
