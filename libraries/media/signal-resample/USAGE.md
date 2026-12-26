# signal-resample: the same sound at another sample rate

A song has 44,100 samples for each second, and the sound card wants 48,000. Play it as it
is, and everybody sings too high and too fast. Drop or repeat samples, and there are
whistles in it that nobody recorded. This library makes the samples that belong there, for
any two rates, while the sound plays.

**For music in a chain or a file, look at [`audio`](../audio/USAGE.md) first.** For a file
from the command line, [SoX](https://sourceforge.net/projects/sox/) and
[FFmpeg](https://ffmpeg.org) do it in one line. A program in C that wants a choice between
speed and quality has [libsamplerate](https://libsndfile.github.io/libsamplerate/). What
you get here: one quality, whose traces are far below what anybody can hear; memory that
you place yourself, 3.6 KB in stereo; exact counts, so that a callback never has to guess;
and no allocation, lock or wait, on a board without an operating system too.

## A first program

A song of yours at the rate that you name: 48,000 for a sound card, 16,000 for a speech
recognizer.

<!-- example: examples/resample_file.cpp -->
```cpp
// Writes a sound file at another sample rate, in 16 bits: resample_file song.wav new.wav 48000
#include <cstdio>
#include <cstdlib>
#include <span>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int failed(const char* what, const char* why) {
  std::printf("%s: %s\n", what, why);
  return 1;
}

int main(int argc, char** argv) {
  if (argc != 4)
    return failed("usage", "resample_file FROM.wav TO.wav 48000");
  char* rest = nullptr;
  const double rate = std::strtod(argv[3], &rest);
  if (*rest != '\0') // "48kHz"
    return failed(argv[3], "not a number");
  if (wav::replaces(argv[2], argv[1]))
    return failed(argv[2], describe(wav::file_error::same_file));
  const auto song = wav::load(argv[1]);
  if (!song)
    return failed(argv[1], describe(song.error()));
  if (const auto no = vtr::signal_resample::refused(song->rate, rate))
    return failed(argv[3], describe(*no));
  if (song->channels > 2)
    return failed(argv[1], "it has more than two channels");

  vtr::signal_resample::resampler<2> converter(song->rate, rate, song->channels);
  wav::sound copy;
  copy.rate = rate;
  copy.channels = song->channels;
  copy.samples.resize(converter.length(song->frames()) * song->channels);

  const auto done = converter.process(song->samples, copy.samples);
  converter.end(std::span(copy.samples).subspan(done.given * song->channels)); // the last ones

  const auto saved = wav::save(argv[2], copy, {.format = wav::pcm16});
  if (!saved)
    return failed(argv[2], describe(saved.error()));
  std::printf("%s: %zu frames for %zu, and still %.2f seconds\n", argv[2], copy.frames(),
              song->frames(), copy.seconds());
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
}
```

Our `song.wav` is three pitches from a formula. The table is measured in the three files
by a script, `examples/resample_file.py`:

<!-- output: examples/resample_file.out -->
```text
$ ./resample_file song.wav card.wav 48000
card.wav: 96000 frames for 88200, and still 2.00 seconds
$ ./resample_file song.wav speech.wav 16000
speech.wav: 32000 frames for 88200, and still 2.00 seconds
           song.wav   card.wav   speech.wav
  440 Hz   -10.5 dB   -10.5 dB   -10.5 dB
 5000 Hz   -14.0 dB   -14.0 dB   -14.0 dB
13000 Hz   -20.0 dB   -20.0 dB  no room for it
 3000 Hz  below -80  below -80  below -80
$ ./resample_file song.wav ./song.wav 48000
./song.wav: this is the file that is being read: write to another one, and rename it then
$ ./resample_file song.wav new.wav 48
48: one sample rate is more than 256 times the other
$ ./resample_file sogn.wav new.wav 48000
sogn.wav: there is no such file
$ ./resample_file loud.wav new.wav 48000
new.wav: 4800 frames for 4410, and still 0.10 seconds
2218 samples were too loud for the file, and are cut
```

What was there is as loud as before, and nothing came to it. 16,000 samples a second
cannot hold a pitch of 13,000 Hz, so that one is taken out. The new file has 16 bits a
sample, whatever the old one had. In a song that is as loud as a file can hold, the new
samples can lie above the old ones and find no room: the program then says how many it
cut. Turn such a song down first.

`resampler<2>` has room for two channels, left and right side by side, or for one.
`process` reads one block and writes another, and stops when either is used up. It returns
how many frames it has `taken` and `given`, a frame being a sample for each channel. `end`
gives those that are still on their way when the song is over, and `length` says before
the start how many there will be, exactly.

Link `vtr::signal-resample`, and `vtr::wav` for the files. (To have a file at another rate
in memory, `wav::load(name, {.rate = 48000})` is these steps in one call.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Listen to a microphone at a lower rate

A microphone gives 48,000 samples a second, and a speech recognizer wants 16,000. The
blocks come one at a time, and each goes through as it comes.

<!-- example: examples/resample_whistle.cpp -->
```cpp
// A microphone gives 48000 samples a second, and a program that understands speech wants
// 16000. Why not take every third sample? Because a whistle would become a voice.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/signal_resample/resampler.hpp>

// How loud a pitch is in a sound at 16000 samples a second.
double level_db(std::span<const float> sound, double hz) {
  double a = 0, b = 0;
  for (int i = 0; i < std::ssize(sound); ++i) {
    a += sound[i] * std::sin(6.283185307 * hz * i / 16000);
    b += sound[i] * std::cos(6.283185307 * hz * i / 16000);
  }
  return 20 * std::log10(2 * std::hypot(a, b) / double(sound.size()) + 1e-9);
}

int main() {
  vtr::signal_resample::resampler<1> ears(48000, 16000); // one channel

  std::array<float, 480> microphone; // 10 ms, as they come in
  std::array<float, 160> speech;     // 10 ms, as they are wanted
  std::array<float, 160> third;
  for (int n = 0; n < 100; ++n) {
    for (int i = 0; i < 480; ++i) {
      const double t = (n * 480 + i) / 48000.0;
      // A voice at 500 Hz, and a whistle at 13000 Hz that 16000 samples cannot hold.
      microphone[i] = float(0.5 * std::sin(3141.592654 * t) + 0.3 * std::sin(81681.40899 * t));
    }
    ears.process(microphone, speech);
    for (int i = 0; i < 160; ++i)
      third[i] = microphone[3 * i];
  }
  std::printf("              500 Hz     3000 Hz\n");
  std::printf("resampled   %5.1f dB  %6.1f dB\n", level_db(speech, 500), level_db(speech, 3000));
  std::printf("every third %5.1f dB  %6.1f dB\n", level_db(third, 500), level_db(third, 3000));
}
```

<!-- output: examples/resample_whistle.out -->
```text
              500 Hz     3000 Hz
resampled    -6.0 dB  -162.4 dB
every third  -6.0 dB   -10.5 dB
```

Someone whistles at 13,000 Hz while a voice speaks. 16,000 samples a second cannot hold
that whistle. Take every third sample, and it is still there, at 3,000 Hz, in the middle
of the voice: this is called aliasing. The resampler takes it out first.

## Feed a sound card

A sound card at 48,000 asks for 480 samples, or for 512. At 44,100 that is 441, or 470 at
one time and 471 at another. You need not know:

<!-- example: examples/resample_card.cpp#card -->
```cpp
vtr::signal_resample::resampler<1> converter(44100, 48000);
std::span<const float> left(music);
const auto callback = [&](std::span<float> block) { // from the sound card
  const auto step = converter.process(left, block);
  left = left.subspan(step.taken);
  const auto given = step.given + converter.end(block.subspan(step.given));
  std::ranges::fill(block.subspan(given), 0.0f); // the music is over
  return given;
};
```

`process` takes what it needs from `left`. When the music has ended, `end` gives what is
still on its way, and then 0:

<!-- output: examples/resample_card.out -->
```text
block  0: needs 553, takes 553, gives 480
block  1: needs 441, takes 441, gives 480
block  2: needs 441, takes 441, gives 480
block  9: needs 441, takes 329, gives 480
block 10: needs 441, takes 0, gives 0
4410 became 4800, 2.54 ms ahead
```

A tenth of a second stays a tenth of a second. If your samples come from somewhere else, a
network or a decoder, `needed(480)` says before the call how many to fetch, to the sample.
The first block needs more, because the resampler looks ahead: 2.5 milliseconds here, and
`window_seconds()` says how much for your two rates. For a sound in memory that is no
delay. For a microphone it is.

`process`, `end` and `needed` are made for a callback: they allocate nothing, take no lock
and throw nothing. All they work with is in the object, 1.8 KB for each channel. A program
that converts also has 60 KB of constants, the filter.

### What it does to the sound

Nothing, as far as 20 kHz: every pitch up to 0.458 of the lower rate (20.2 kHz at 44,100)
is as loud as before, to a millionth of a decibel. Beside a tone as loud as possible,
everything that was not there before is at least 141 dB lower. The noise of 16 bits is at
98 dB. From 20.2 to 22 kHz, pitches get softer; what is higher and does not fit is gone.
([How this is measured](README.md#limits-and-frames).)

A click is the hardest sound for it. This is a single sample, seen between the samples
(the line), and the samples that a card at 48,000 gets (the dots):

![A click that swings a little before and after itself](examples/resample_picture.svg)

The swing before the click is the price for leaving every other pitch in its place. It is
at the edge of what the lower rate can hold, 21 kHz here, and nearly no grown-up hears
that. Between low rates it is lower and longer: at 16,000 it is at 7.7 kHz, up to 7
milliseconds before, and a very sharp click can sound a little softened.

## When it goes wrong

Two rates that cannot be are refused. Where they come from a file or a person, ask
`refused` first:

<!-- example: examples/resample_refused.cpp#ask -->
```cpp
for (const auto& [from, to] : typed) {
  if (const auto no = vtr::signal_resample::refused(from, to)) {
    std::printf("%g to %g: %s\n", from, to, describe(*no));
    continue;
  }
  const vtr::signal_resample::resampler<2> converter(from, to);
  std::printf("%g to %g: %zu bytes\n", from, to, sizeof converter);
}
```

<!-- output: examples/resample_refused.out -->
```text
44100 to 48000: 3648 bytes
44100 to 0: a sample rate is from 1 to 4000000 a second
100 to 48000: one sample rate is more than 256 times the other
```

The constructor throws `vtr::invalid_argument` for the same reasons. A sample that is no
number becomes silence, and `replaced()` counts them: look at it when a sound has holes.

Between two samples a wave can be higher than at any of them, and the new samples may lie
just there. So a sound that touches full scale can come out a little above it. That is no
matter for floats; turn it down before you make 16 bits of it.

## Testing your program

Send a tone whose pitch you know, and compare what comes out with the same tone at the new
rate: sample 480 at 48,000 is where sample 441 was at 44,100, because nothing is shifted.
Leave out the first and last 2.5 milliseconds, where the tone begins and ends with a
click. Any blocks give the same samples, bit for bit, so a test needs only one size.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Two rates in, two calls, and the sound is as it was. Two sound cards whose clocks drift
apart need a ratio that moves while it runs, which this does not have.
