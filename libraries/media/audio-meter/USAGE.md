# audio-meter: how loud a recording is, and what is wrong with it

A recording plays, and something is off: too quiet, distorted, a channel that is dead. Or
two songs follow each other, and the second one makes everybody reach for the volume. This
library says in numbers what is wrong before anyone listens: the peak, also between the
samples, the average level, an offset that should not be there, and the loudness in LUFS,
which is what broadcasters and streaming services go by.

![A waveform as an audio editor draws it: the peaks light, the RMS level
dark](examples/meter_picture.svg)

**For a file on your desk, look at [FFmpeg](https://ffmpeg.org) first:** its `ebur128`
filter prints the loudness and `loudnorm` corrects it, for MP3 and all the others too. For a
program in C, [libebur128](https://github.com/jiixyj/libebur128) is small, and older than
this library by many years; it has the loudness range, which is not here. What you get from
this one: headers alone and no heap, so it runs in a sound card's callback and on a board
without an operating system; and sample rates from 8 kHz on that read the same as 48 kHz.

## A first program

Give it a recording, and it says how loud broadcasters would call it, and what each
channel is like.

<!-- example: examples/meter_file.cpp -->
```cpp
// How loud is this recording, and what is wrong with it? meter_file talk.wav
#include <cstdio>
#include <span>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>
#include <vtr/wav/file.hpp>

namespace meters = vtr::audio_meter;

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: meter_file FILE.wav");
    return 1;
  }
  auto file = vtr::wav::open(argv[1]);
  if (!file) {
    std::printf("%s: %s\n", argv[1], describe(file.error()));
    return 1;
  }
  if (const auto no = meters::loudness_refused(file->form())) { // a film's six channels, say
    std::printf("%s: %s\n", argv[1], describe(*no));
    return 1;
  }

  const meters::layout<2> like{file->rate(), file->channels()}; // room for two, or one
  meters::loudness loudness(like);
  meters::true_peak peak(like);
  meters::meter level(like);
  const auto end = file->each_block([&](std::span<const float> block) {
    loudness.process(block);
    peak.process(block);
    level.process(block);
  });
  peak.finish();
  if (!end)
    std::printf("only the beginning could be read: %s\n", describe(end.error()));

  std::printf("%s: %.1f seconds\n", argv[1], double(file->frames_read()) / file->rate());
  if (const auto all = loudness.integrated())
    std::printf("%.1f LUFS: change it by %+.1f dB for a podcast, %+.1f dB for European TV\n",
                all->value, -16 - all->value, -23 - all->value);
  else
    std::puts("too quiet or too short to have a loudness");
  for (unsigned channel = 0; channel < file->channels(); ++channel) {
    const auto r = level.read(channel);
    std::printf("channel %u: peak %6.1f dB, average %6.1f dB, offset %+.2f\n", channel + 1,
                peak.read(channel).value, r.rms_db(), r.dc);
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the numbers"), 1;
  return end ? 0 : 1;
}
```

Our `talk.wav` is a quiet voice made by a formula, with a fault in the second channel;
after it come sounds whose numbers are known, and what cannot be measured:

<!-- output: examples/meter_file.out -->
```text
$ ./meter_file talk.wav
talk.wav: 4.0 seconds
-27.0 LUFS: change it by +11.0 dB for a podcast, +4.0 dB for European TV
channel 1: peak  -20.0 dB, average  -27.3 dB, offset +0.00
channel 2: peak  -16.8 dB, average  -18.4 dB, offset +0.12
$ ./meter_file sine.wav
sine.wav: 2.0 seconds
-3.0 LUFS: change it by -13.0 dB for a podcast, -20.0 dB for European TV
channel 1: peak    0.0 dB, average   -3.0 dB, offset +0.00
$ ./meter_file click.wav
click.wav: 0.1 seconds
too quiet or too short to have a loudness
channel 1: peak   -5.7 dB, average   -9.0 dB, offset +0.02
$ ./meter_file film.wav
film.wav: with more than two channels, it has to be said which loudspeaker each is for
$ ./meter_file half.wav
only the beginning could be read: the file ends too early
half.wav: 1.0 seconds
-3.0 LUFS: change it by -13.0 dB for a podcast, -20.0 dB for European TV
channel 1: peak    0.0 dB, average   -3.0 dB, offset +0.00
```

The talk is 11 dB softer than a podcast should be. Its second channel is hardly heard and
rides 0.12 above the middle, as a bad cable makes it: that is the offset, 0 in a good
recording. LUFS counts as an ear does, and leaves the pauses out. A decibel is measured
from full scale, a sample of 1. The average is the RMS level, the root of the mean of the
squares. The peak is looked for between the samples too, where a loudspeaker's curve goes.

Look at the peak before you turn a recording up: 11 dB more is fine here, but a peak of -3
dB would end up far above full scale, and be cut off. The next section heeds both. And a
file with one channel, played by two loudspeakers, is 3 dB louder than what is counted
here: `sine.wav` would be 0 LUFS there.

A `layout` says how the samples lie: so many a second, left and right side by side. The
`2` is how many channels there is room for; in a program that knows them, `stereo(48000)`
says it all. `process` takes blocks of any length, as they come. The meters hold what they
need, so they allocate nothing. Link `vtr::audio-meter`, and `vtr::wav` for the file.

(`examples/meter_picture.cpp` draws the picture: a reading for each column.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Make two songs equally loud

RMS counts a deep bass as much as a voice, and an ear does not, so songs are compared in
LUFS: -16 is usual for music and podcasts on the web, -23 on European television. With
[`audio`](../audio/USAGE.md), a sound in memory is measured in one call, and the
difference of two loudnesses is what to turn it by.

<!-- example: examples/meter_match.cpp#match -->
```cpp
const auto loudness = audio::loudness_of(*song);
if (!loudness) { // it is too short, for example
  std::printf("%s: %s\n", from, describe(loudness.error()));
  continue;
}
const audio::decibels peak = audio::true_peak_of(*song);
const audio::decibels change = std::min(-16_LUFS - *loudness, -1_dB - peak);
```

The second limit is for the peaks: what a loudspeaker makes of the samples can swing above
the highest of them, and `true_peak_of` finds that. A song with one loud clap stays softer
than the others, and the clap is not cut off. To make it as loud as the others all the same,
put a [`limiter`](../audio/USAGE.md#make-it-as-loud-as-the-others) behind the gain.

<!-- output: examples/meter_match.out -->
```text
a loud one and a quiet one, before:
  first.wav: -4.8 LUFS, peak -1.3 dB, changed by -11.2 dB
  second.wav: -24.8 LUFS, peak -21.3 dB, changed by 8.8 dB
a loud one and a quiet one, after:
  first.wav: -16.0 LUFS, peak -12.6 dB, changed by 0.0 dB
  second.wav: -16.0 LUFS, peak -12.6 dB, changed by 0.0 dB
a quiet one with a clap, and one of 0.3 seconds, before:
  first.wav: -30.4 LUFS, peak -4.1 dB, changed by 3.1 dB
  second.wav: the sound is too quiet or too short to have a loudness
a quiet one with a clap, and one of 0.3 seconds, after:
  first.wav: -27.3 LUFS, peak -1.0 dB, changed by 0.0 dB
  second.wav: the sound is too quiet or too short to have a loudness
```

`after` is the program run on its own results: there is nothing left to do.

## Watch it while it plays

The same two meters take a sound card's blocks. `momentary` is the last 0.4 seconds, for a
needle that jumps; `short_term` the last 3 seconds; `integrated` all since the start. Each
gives nothing until there was enough sound.

<!-- example: examples/meter_live.cpp#watch -->
```cpp
loudness.process(block);
peak.process(block);
if (n % 200 != 199)
  continue;
const auto now = loudness.momentary(), whole = loudness.integrated();
if (now && whole)
  std::printf("%2d s: now %6.1f LUFS, all of it %5.1f LUFS, peak %4.1f dB\n", (n + 1) / 100,
              now->value, whole->value, peak.read().value);
```

<!-- output: examples/meter_live.out -->
```text
 2 s: now  -13.9 LUFS, all of it  -7.0 LUFS, peak -5.2 dB
 4 s: now   -5.4 LUFS, all of it  -7.8 LUFS, peak -5.2 dB
 6 s: now  -19.7 LUFS, all of it  -7.9 LUFS, peak -5.2 dB
 8 s: now -120.0 LUFS, all of it  -7.9 LUFS, peak -5.2 dB
10 s: now   -6.6 LUFS, all of it  -8.7 LUFS, peak -5.2 dB
```

The pause from second 6 to 8 is -120 in the first column, the least that is ever shown, and
does not count in the second. A `loudness` takes 26 KB of memory, and 18 KB as
`loudness<2, 48000>`, which takes no higher rates; `true_peak` is under a kilobyte. All of
these calls are made for the audio thread: no allocation, no lock, and the same amount of
work for each sample.

## Show a level that moves

For a bar on a screen, read twenty times a second and let the meter start again: `reset`
clears the numbers and nothing else. `audio` is short for `vtr::audio_meter`.

<!-- example: examples/meter_bars.cpp#loop -->
```cpp
audio::meter level(audio::mono(rate));
const int block = rate / 20;
for (int at = 0; at < std::ssize(sound); at += block) {
  level.process(std::span(sound).subspan(at, block));
  std::printf("%.2f s %s\n", double(at + block) / rate, bar(level.read(0)).c_str());
  level.reset(); // the next bar starts from nothing
}
```

The bar is a string:

<!-- example: examples/meter_bars.cpp#bar -->
```cpp
// -48 to 0 dB in 48 characters: `=` up to the RMS level, `|` at the peak.
std::string bar(const audio::reading& r) {
  const auto place = [](double db) { return std::clamp(int(48 + db), 0, 48); };
  std::string text(place(r.rms_db()), '=');
  text.resize(place(r.peak_db()), ' ');
  return text + '|';
}
```

A drum, struck once and dying away:

<!-- output: examples/meter_bars.out -->
```text
0.05 s =========================================     |
0.10 s ===================================     |
0.15 s =============================     |
0.20 s =======================     |
0.25 s =================     |
0.30 s ===========     |
0.35 s =====     |
0.40 s     |
0.45 s |
0.50 s |
```

## When it goes wrong

Not every sound has a loudness, and `loudness_of` says why, in words for the person who
runs the program. A film's channels have to be named, since the standard counts the
loudspeakers at the sides more and the one for the bass not at all.

<!-- example: examples/meter_refused.cpp#refused -->
```cpp
for (const auto& [name, song] : songs)
  if (const auto heard = audio::loudness_of(song); !heard)
    std::printf("%s: %s\n", name, describe(heard.error()));

if (const auto film = audio::loudness_of(songs[2].song, audio::surround_5_1(48000)))
  std::printf("the film: %.1f LUFS\n", film->value);
```

A sample that is no number is taken for silence, and counted, so one of them does not spoil
the reading of an hour:

<!-- example: examples/meter_refused.cpp#broken -->
```cpp
auto broken = tone(2, 48000, 1);
broken.samples[1001] = std::nanf("");
audio::loudness loudness(audio::stereo(48000));
const std::size_t silenced = loudness.process(broken.samples);
std::printf("%zu sample was no number, and is silence\n", silenced);
```

<!-- output: examples/meter_refused.out -->
```text
a click: the sound is too quiet or too short to have a loudness
silence: the sound is too quiet or too short to have a loudness
a film: with more than two channels, it has to be said which loudspeaker each is for
a toy: this meter does not measure sounds of this sample rate
the film: -15.4 LUFS
1 sample was no number, and is silence
```

A meter whose form your program writes itself throws `invalid_argument` for one that cannot
be, as `stereo(0)`. A program that must not lose such a frame unseen, or that counts its
channels only when it runs, takes `processor`, the part underneath: its memory is an array
of yours, and it refuses a broken frame and names the channel.

## Testing your program

Give it sounds whose numbers you know. A sine of 1000 Hz that touches full scale in both
channels has a peak of 0 dB, an RMS level of -3 dB and a loudness of 0 LUFS; in one channel
alone the loudness is -3. The numbers do not depend on how the sound was cut into blocks.

Sounds need no file. Here are two channels, each with a fault, that a warning light in
your program would have to see:

<!-- example: examples/meter_faults.cpp -->
```cpp
// Is this recording any good? Measures both channels of one that is not.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_meter/meter.hpp>

namespace meters = vtr::audio_meter;

// Two seconds of stereo: the left microphone was too close, the right one's cable is bad.
std::vector<float> recording() {
  std::vector<float> sound; // left, right, left, right
  for (int i = 0; i < 96000; ++i) {
    const double voice = std::sin(0.03 * i) * std::sin(0.0002 * i);
    sound.push_back(float(1.4 * voice));
    sound.push_back(float(0.05 * voice + 0.12));
  }
  return sound;
}

int main() {
  meters::meter level(meters::stereo(48000));
  level.process(recording());

  for (const int channel : {0, 1}) {
    const auto r = level.read(channel);
    std::printf("%-5s  peak %5.1f dB  RMS %5.1f dB  offset %+.2f  above full scale %4.1f %%\n",
                channel ? "right" : "left", r.peak_db(), r.rms_db(), r.dc,
                100.0 * double(r.over_unity) / double(r.count));
  }
}
```

<!-- output: examples/meter_faults.out -->
```text
left   peak   2.9 dB  RMS  -3.2 dB  offset +0.00  above full scale 19.3 %
right  peak -15.4 dB  RMS -18.2 dB  offset +0.12  above full scale  0.0 %
```

The left one is too loud: a fifth of it is above full scale, which a file of 16 bits has
no room for. The right one is quiet, and has the offset of a bad cable.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The loudness is that of ITU-R BS.1770-6 (December 2026), and it reads right on 21 of the 23
test signals of the EBU, at two sample rates where they have one. The two that are left are
recordings to be fetched, and were not tried. The loudness range (LRA) is not in it, nor
what a true-peak limiter would do about a peak.

- Held by the release check: `tests/test.cpp`.
