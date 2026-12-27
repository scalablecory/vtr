# audio: make a recording better, or a sound that is playing

Someone recorded a talk beside a road. There is a rumble under it, half of the words are
whispered, and all of it is too quiet. Three effects mend that, and each is a line: cut
what is below 80 Hz, even out the loud and the quiet, turn it up. The same effects run in
a sound card's callback, where a program may not wait for anything, and a knob can turn
them while the music plays.

![A recording with a rumble and words that get lost, and the same after three
effects](examples/audio_picture.svg)

**For one file, look at [FFmpeg](https://ffmpeg.org) first:** its `highpass`,
`acompressor` and `volume` do this from the command line, and it reads MP3 and all the
others. For a plug-in in a music program, or a program with windows and knobs, take
[JUCE](https://juce.com). To play sound through a loudspeaker with few lines, take
[miniaudio](https://miniaud.io). What is not here:

- A loudspeaker or a microphone: this library changes samples, and the program moves them.
- Echo, reverb, and a change of the pitch.
- Files other than WAV, which come from [`wav`](../wav/USAGE.md).

What you get for it: headers alone, with nothing to install; effects of your own beside
the ready ones; settings that change without a click; a sentence, and not a wrong sound,
where a filter cannot be; and all of it on a board without an operating system too.

## A first program

The talk, made better.

<!-- example: examples/audio_voice.cpp -->
```cpp
// Makes a recording of a voice better: no rumble, even, and a little louder.
#include <chrono>
#include <cstdio>
#include <vtr/audio/chain.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace wav = vtr::wav;
using namespace vtr::audio::literals;
using namespace std::chrono_literals;

int main() {
  auto talk = wav::load("talk.wav");
  if (!talk) {
    std::printf("talk.wav: %s\n", describe(talk.error()));
    return 1;
  }

  const auto better = audio::apply(
      *talk, audio::high_pass(80_Hz),
      audio::compressor{.threshold = -24_dB, .ratio = 4, .attack = 5ms}, audio::gain(6_dB));
  if (!better) { // a filter that this recording's sample rate cannot have, for example
    std::printf("talk.wav: %s\n", describe(better.error()));
    return 1;
  }

  if (const auto saved = wav::save("better.wav", *talk); !saved) {
    std::printf("better.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::printf("better.wav: %.1f seconds\n", talk->seconds());
}
```

Run on two seconds of a talk; on one with 11025 samples a second; on one that was cut off
while it was copied; and with no file there:

<!-- output: examples/audio_voice.out -->
```text
48000 samples a second:
  better.wav: 2.0 seconds
11025 samples a second:
  better.wav: 2.0 seconds
cut off:
  talk.wav: the file ends too early
no recording:
  talk.wav: there is no such file
```

The effects run in the order in which they stand. A pitch, a level and a time have units,
so nobody has to guess whether `6` is louder by 6 dB or six times. `compressor` turns down
what is louder than `threshold`: of 4 dB above it, 1 is left. That makes room, and `gain`
uses it. What you do not set has a value that suits a voice.

If one note of the bass shakes the room, or each "s" hisses, `hold_back(73_Hz)` turns only
that band down, and only while it is too loud: it is in `<vtr/audio/band.hpp>`, and
[`audio-dynamics`](../audio-dynamics/USAGE.md) shows it.

`better.wav` holds 32-bit floats, which lose nothing and cannot be too loud. Link
`vtr::audio` and `vtr::wav`.

(`examples/audio_picture.cpp` draws the picture, with the same three effects.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Change a recording that does not fit in memory

A concert of three hours, block by block. `chain_for` makes the effects for whatever form
the file has, up to 8 channels, and `process` changes a block in place.

<!-- example: examples/audio_concert.cpp#chain -->
```cpp
auto clean = audio::chain_for(*concert, audio::high_pass<4>(30_Hz), audio::notch(50_Hz, 10),
                              audio::high_shelf(8_kHz, 2_dB));
if (!clean) { // "the high shelf at 8000 Hz needs more than 16000 samples a second, ..."
  std::printf("concert.wav: %s\n", describe(clean.error()));
  return 1;
}
const auto saved = wav::save("clean.wav", *concert, {.format = wav::pcm16},
                             [&](std::span<float> block) { clean->process(block); });
```

<!-- output: examples/audio_concert.out -->
```text
48000 samples a second:
  clean.wav: 2.0 seconds
11025 samples a second:
  concert.wav: the high shelf at 8000 Hz needs more than 16000 samples a second, and this sound has 11025
cut off:
  clean.wav: 1.5 seconds
  concert.wav ends too early: clean.wav has what was there
no recording:
  concert.wav: there is no such file
```

At 11025 samples a second there is no 8 kHz to turn up, so the program gets a sentence for
the person who runs it. `high_pass<4>` is a steeper cut, 24 dB for each octave; `notch`
takes one pitch out, here the hum of the mains, and its `10` says how little goes with it.

A whole recording and a block-wise one come out with the same bits, whatever the blocks.

## Make it as loud as the others

A quiet talk is to go into a film, and somebody claps in it. The film has 48,000 samples a
second and the talk 44,100; and turned up as far as the words need, the clap would
crackle. `song` is the talk, and `loudness` what `audio::loudness_of` says of it.

<!-- example: examples/audio_master.cpp#master -->
```cpp
const auto done = audio::apply(song, audio::to_rate(48_kHz), audio::gain(-16_LUFS - *loudness),
                               audio::limiter{.ceiling = -1_dB});
```

<!-- output: examples/audio_master.out -->
```text
as it was     -30.3 LUFS, peak  -7.2 dB, 44100 samples a second
only the gain -16.0 LUFS, peak   7.1 dB, 44100 samples a second
all three     -17.4 LUFS, peak  -1.0 dB, 48000 samples a second
```

Over 0 dB a loudspeaker crackles. `limiter` hears each peak before it comes, and turns the
sound down for that moment and no longer: the words keep their loudness, and the clap
keeps its form. (The 1.4 dB between -16 and -17.4 were the claps' own.) No sample is above
the ceiling, nor is the curve between two samples (true peak, as BS.1770 counts it). A
meter that looks closer than the standard asks can find 0.06 dB more, and 1.3 dB in noise
that goes up to half of the rate. The limiter belongs at the end: what is made louder
after it is over the ceiling again.

`to_rate` makes the samples for another rate, any from 1 to 4,000,000. Up to 20 kHz a
pitch is as loud as before, and nothing comes along that anybody could hear:
[`signal-resample`](../signal-resample/USAGE.md) has the numbers, and the filter alone.
The effects before it run at the old rate and those after it at the new one. It is the one
effect for which `apply` needs memory. Where there is not enough, you get a refusal, and
the sound is as it was.

Both headers are apart: `<vtr/audio/limiter.hpp>` and `<vtr/audio/rate.hpp>`. A program
that does not use `to_rate` does not carry its filter, 60 KB.

A sound that is live has two blocks then, one for each rate. `needed` says how many
samples the next block wants:

<!-- example: examples/audio_call.cpp#call -->
```cpp
audio::chain call{audio::mono(8000), audio::high_pass(300_Hz), audio::to_rate(48_kHz),
                  audio::limiter{}};

void play(std::span<float, 480> block) noexcept {
  // 80 samples each time, and for the first block `window_seconds()` more, which is 128.
  std::array<float, 80 + 128> heard;
  const auto voice = std::span(heard).first(call.needed(block.size()));
  for (float& sample : voice)
    sample = next_sample();
  call.process(voice, block);
}
```

<!-- output: examples/audio_call.out -->
```text
block 0 took 207 samples
block 1 took 80 samples
block 2 took 80 samples
after a second: -1.0 dB, 15.8 ms ahead
```

Looking ahead takes time, and here it is 15.8 ms, most of them for the change from so low
a rate. From 44,100 to 48,000 it is 2.5 ms. When the call is over, `end(block)` gives what
is left.

## Turn the bass up, and nothing crackles

A radio gets 9 dB more bass. What it plays is often as loud as a file can be, so there has
to be room for the 9 dB first: everything is turned down in front of the filter.
`with_room(warm)` does that and asks nothing more of you. No tone is above 0 dB then, but
voices are 9 dB softer, and most music does not need so much. This radio learns it:

<!-- example: examples/audio_evening.cpp#room -->
```cpp
const auto warm = audio::low_shelf(200_Hz, 9_dB);
audio::chain radio{audio::mono(48000), with_room(warm, audio::remembers{}), audio::limiter{}};
```

An evening on it. Between two programs are some seconds of silence:

<!-- output: examples/audio_evening.out -->
```text
the news       9.0 dB softer at first,  9.0 at the end; the last hour needed  0.0
a quiet song   1.0 dB softer at first,  1.1 at the end; the last hour needed  1.1
a guitar       2.1 dB softer at first,  2.1 at the end; the last hour needed  1.1
a loud song    2.1 dB softer at first,  5.9 at the end; the last hour needed  5.9
the weather    6.9 dB softer at first,  6.9 at the end; the last hour needed  5.9
a recording needs 4.5 dB, and is as loud as it can be
```

The first program is as soft as it would be without learning. In the pause after it the
radio gets louder, and a program that is loud itself turns it down gently, 1 dB a second.
Until it is down, the `limiter` keeps the peaks below 0 dB. Without one, or the word that
something behind the chain does that (`limited_behind{}`), the program does not compile.
While something plays, the radio never gets louder by itself: that would sound like
breathing.

Four ways are ready, and `audio::chosen` is a setting for all of them:

| | what one hears |
|---|---|
| `full{}`, or nothing named | the softest, always the same, with room for the loudest bass |
| `remembers{}` | soft at first, and as loud as the last hour allows after the next pause |
| `sinks{}` | louder from the start; a loud song gets a little softer while it plays |
| `gives_way{}` | the same, but half of that is taken from the bass and not from the voices |

What the radio has learned is one number, for a display or for the next evening:
`radio.running<0>().needed()`. Start with it, `remembers{.needed = kept}`, and the first
program is not soft. A way of your own is a struct with two functions, where it begins and
how fast it makes room; `<vtr/audio/room.hpp>` says which.

A recording in memory needs none of this, since all of it can be heard first:

<!-- example: examples/audio_evening.cpp#song -->
```cpp
const auto needed = audio::needed_by(song, warm);
if (!needed || !audio::apply(song, audio::gain(-*needed), warm))
  std::printf("this song cannot have more bass\n");
```

## Put an effect of your own into a sound card's callback

A voice on an old telephone: no lows, no highs, and a carbon microphone that distorts. The
library has no carbon microphone. A function from a sample to a sample is an effect too.

<!-- example: examples/audio_telephone.cpp -->
```cpp
// A voice on an old telephone, and a knob between the voice and the telephone. `play` is
// what a sound card calls for each block: it does not allocate, lock or throw.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio/chain.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;

std::atomic<float> knob = 1; // another thread turns it, from 0 to 1

audio::chain telephone{audio::stereo(48000), audio::high_pass(300_Hz), audio::low_pass(3.4_kHz),
                       [](double x) noexcept { return x / (1 + std::fabs(x)); }, // the carbon
                       audio::gain(6_dB)};

void play(std::span<float> block) noexcept {
  telephone.set_strength(knob); // glides there
  telephone.process(block);
}

int main() {
  std::array<float, 2 * 480> block;
  for (int n = 0; n < 100; ++n) {
    if (n == 50)
      knob = 0.5F;
    for (std::size_t i = 0; i < block.size(); ++i)
      block[i] = float(0.5 * std::sin(0.02 * double(n * 480 + i / 2)));
    play(block);
  }
  std::printf("left %.2f, right %.2f\n", double(block[958]), double(block[959]));
}
```

<!-- output: examples/audio_telephone.out -->
```text
left -0.15, right -0.15
```

`play` is what a sound card calls, some hundred times a second, and it has to be done in
time. So once a chain is made, `process`, `set` and `set_strength` allocate nothing, take
no lock, throw nothing, and do no more work for silence or for a broken sample than for
music. The chain holds all its memory: put it where you like, `sizeof` says how large it
is. Only a `limiter` adds a delay, 1.8 ms, and `delay()` says it in frames.

`process` returns how many samples were no numbers, or too large for a `float`. Those
become silence, or the largest number there is, and the effects go on undisturbed: count
them, and you know of a broken plug or a bug before anyone hears it.

An effect that needs to know more is an object. `start` tells it the rate and the number
of channels, once; `process` then gets whole frames, left and right side by side, 64 at
most:

<!-- example: examples/audio_tremolo.cpp#tremolo -->
```cpp
class tremolo {
public:
  // Once, when the chain is made.
  void start(double rate, unsigned channels) noexcept {
    step_ = 2 * std::numbers::pi * 4 / rate;
    channels_ = channels;
  }
  // For each piece: whole frames, left and right side by side.
  void process(std::span<double> frames) noexcept {
    for (; !frames.empty(); frames = frames.subspan(channels_)) {
      const double volume = 0.7 + 0.3 * std::sin(turn_);
      for (double& sample : frames.first(channels_))
        sample *= volume;
      turn_ = std::fmod(turn_ + step_, 2 * std::numbers::pi);
    }
  }

private:
  double step_ = 0, turn_ = 0;
  unsigned channels_ = 1;
};
```

<!-- example: examples/audio_tremolo.cpp#amplifier -->
```cpp
audio::chain amplifier{audio::stereo(48000), audio::high_pass(60_Hz), tremolo{},
                       audio::gain(-3_dB)};
```

<!-- output: examples/audio_tremolo.out -->
```text
how loud a steady tone is, forty times a second:
******************************
**********************************
***********************************
**********************************
******************************
***********************
******************
**************
******************
***********************
```

Your own effects must be `noexcept`; the compiler says so if one is not. The library makes
what they return finite, and cannot make them quick.

## Fade from one sound to the next

A garden for a game or a museum: rain that never ends, then birds, then silence. A
`player` reads the sounds from memory and mixes what is heard.

<!-- example: examples/audio_fade.cpp -->
```cpp
// Plays rain over and over, fades to birds in two seconds, and to silence at the end.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vtr/audio/player.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
using namespace std::chrono_literals;

int main() {
  const auto rain = vtr::wav::load("rain.wav"), birds = vtr::wav::load("birds.wav");
  if (!rain || !birds) {
    std::printf("%s\n", describe(rain ? birds.error() : rain.error()));
    return 1;
  }

  audio::player garden(audio::stereo(48000));
  if (const auto on = garden.play(*rain, {.again = true}); !on) {
    std::printf("rain.wav: %s\n", describe(on.error())); // six channels, for example
    return 1;
  }

  std::array<float, 2 * 480> block; // what a sound card asks for, a hundredth of a second
  float loudest = 0;
  for (int n = 0; garden.playing(); ++n) {
    if (n == 400 && !garden.fade_to(*birds, 2s))
      return 1;
    if (n == 800)
      garden.stop(3s);
    garden.fill(block);

    for (const float sample : block)
      loudest = std::max(loudest, std::fabs(sample));
    if (n % 100 == 99) {
      const int marks = std::min(20, int(20 * loudest));
      std::printf("second %2d %s\n", n / 100 + 1, &"####################"[20 - marks]);
      loudest = 0;
    }
  }
}
```

How loud each second gets, and what happens with a rain that has six channels:

<!-- output: examples/audio_fade.out -->
```text
rain at 44100 samples a second, birds at 48000:
  second  1 ########
  second  2 #########
  second  3 #########
  second  4 ########
  second  5 ###############
  second  6 ###################
  second  7 #################
  second  8 #################
  second  9 #################
  second 10 ###############
  second 11 ########
rain for six loudspeakers:
  rain.wav: this sound has other channels than the player: it needs as many, or one
```

While one goes and the other comes, both together stay as loud as each alone. `play` takes
over at once, in a hundredth of a second, so that nothing clicks; `stop` lets everything
go. Press as often as you like, also in the middle of a fade: each sound goes on from the
level that it has. A mono sound goes to every loudspeaker. A sound may have any sample
rate: the rain is at 44,100 and the birds are at 48,000, and nobody has to know.

`play`, `fade_to`, `stop` and `fill` keep the law of the callback, as a chain does. The
player holds no copy of a sound, so `rain` and `birds` must live until they are no longer
heard. For two *songs*, make them [equally
loud](../audio-meter/USAGE.md#make-two-songs-equally-loud) first; `loudness_of` and
`true_peak_of` in `<vtr/audio/loudness.hpp>` say by how much.

**On a small chip, say `same_rate`.** The filter for other rates is 60 KB in the program,
and the player for two loudspeakers has 15 KB of memory for it. On a PC that is nothing. A
chip that rings a bell has sounds made for it, at the rate of its own loudspeaker:

<!-- example: examples/audio_doorbell.cpp#doorbell -->
```cpp
constexpr double rate = 16000;

// Made by the compiler: nothing is computed on the chip, and nothing copied to its memory.
struct note {
  std::array<float, 4000> samples{};
  constexpr explicit note(double hz) {
    for (int i = 0; i < 4000; ++i)
      samples[i] = float(0.5 * (1 - i / 4000.0) * fmath::sin(2 * fmath::pi * hz * i / rate));
  }
  constexpr audio::form form() const { return {rate, 1}; }
};
constexpr note ding(660), dong(523);

audio::player<1, audio::same_rate> bell(audio::mono(rate));
static_assert(sizeof(bell) < 512); // bytes: all the memory that it needs

void on_audio(std::span<float> block) noexcept { bell.fill(block); }
```

<!-- output: examples/audio_doorbell.out -->
```text
rang for 45 hundredths of a second
```

Such a player refuses a sound with another rate, by name (`other_rate`), and has none of
the filter in it.

## Turn a knob while it plays

A radio with five sounds, and someone who cannot decide: a new one every 7 milliseconds.

<!-- example: examples/audio_presets.cpp#presets -->
```cpp
const struct {
  const char* name;
  audio::filter<> sound;
} presets[]{{"flat", audio::peak(1_kHz, 0_dB)},
            {"warm", audio::low_shelf(200_Hz, 6_dB)},
            {"voice", audio::peak(2.5_kHz, 8_dB)},
            {"soft", audio::high_shelf(6_kHz, -12_dB)},
            {"radio", audio::band_pass(1_kHz, 0.5)}};

audio::chain radio{audio::mono(48000), presets[0].sound};
std::array<float, 48> block; // a thousandth of a second
float last = 0, step = 0;    // the largest one between two samples: a click has a large one
for (int n = 0; n < 1000; ++n) {
  if (n % 7 == 0) { // someone cannot decide
    const auto& next = presets[n / 7 % 5];
    if (const auto done = radio.set(next.sound); !done)
      std::printf("%s: %s\n", next.name, describe(done.error()));
  }
```

<!-- output: examples/audio_presets.out -->
```text
largest step 0.012; in the sound itself 0.009
```

A click is a step from one sample to the next that the music does not have. Here the
largest is about as large as the tone's own. A gain glides to its new value in 20 ms. A
new filter first runs unheard until it has settled, and then the old one fades into it:
for a high-pass at 100 Hz that is 36 ms after the press, for a very narrow notch it can
take seconds. What is pressed meanwhile waits, and the last wish wins.

Two more effects follow the sound: `hold_back` turns down one band while it is too loud,
and `duck` a whole sound while a voice speaks.
[`audio-dynamics`](../audio-dynamics/USAGE.md) shows both. For a display,
`sound.turned<audio::held_band>()` says how far the band is down after the last block.

`set(gain(-3_dB))` finds the effect by its type. All filters of one steepness are one
type, so with two of them say which: `set<1>(audio::peak(1_kHz, 3_dB))`, the first being
0. `set_strength(0.5)` mixes the changed sound half and half with the one that came in.

`set` and `process` belong to one thread. A knob in another one goes through an atomic, as
in the telephone.

## When it goes wrong

- `apply` and `chain_for` return a `refusal`, and `describe` makes a sentence of it, with
  the effect, its pitch and the sound's rate, as above. `apply` has then changed nothing.
- `audio::chain{audio::stereo(48000), ...}` is for a form that you wrote yourself, so a
  mistake in it is a mistake in the program: it throws `vtr::invalid_argument`.
- `set`, `play` and `fade_to` return an `audio::error`, and what is heard goes on.
- A block that ends inside a frame is stopped at once, with a panic: left and right would
  change places for good.

Turned up too far, a sound is louder than a loudspeaker can go. The chain lets it through,
because floats can hold it. The place where it becomes 16 bits is where it is cut, and
`wav::save` counts what it cut. A `limiter` at the end of the chain leaves nothing to cut.

## Testing your program

There is no clock and no sound card in it. Give the chain a sound that you made, a tone at
the pitch you care about, and measure what comes out; the same sound gives the same
samples each time. Two sounds find most mistakes in an effect of your own: silence, and
one with a `NaN` in it.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Each effect is tested against the numbers that its name promises. They mend a voice, tune
a room, fade a garden and make a recording as loud as the others. For a whole mix you will
miss echo and reverb.
