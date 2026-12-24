# wav: sound files, written and read

You have a sound in memory and want a file that any player opens. Or you have a file and
want its samples, without trusting that it is well formed or that it fits in memory. This
library writes and checks the WAV container; opening the file and moving its bytes is
your program's part, so it also runs where there are no files.

## A first program

Three bell notes, in a file you can play.

<!-- example: examples/wav_chime.cpp -->
```cpp
// Writes chime.wav: three bell notes, ready to play.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <span>
#include <vector>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/wav/wav.hpp>

int main() {
  const vtr::wav::description format{.channels = 1, .sample_rate = 48000};

  std::vector<float> sound(2 * format.sample_rate); // two seconds, silent
  int start = 0;
  for (const double pitch : {523.25, 659.25, 783.99}) { // C, E, G
    for (int i = start; i < std::ssize(sound); ++i) {
      const double t = double(i - start) / format.sample_rate;
      const double bell = std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t);
      sound[i] += float(0.3 * bell);
    }
    start += 9600; // the next note, 0.2 seconds later
  }

  const auto header = vtr::wav::header_bytes(format);
  std::vector<std::byte> bytes(header + sound.size() * format.frame_bytes());
  if (!vtr::wav::write_header(format, sound.size(), bytes) ||
      !vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header)))
    return 1;

  std::FILE* file = std::fopen("chime.wav", "wb");
  if (!file)
    return 1;
  const auto written = std::fwrite(bytes.data(), 1, bytes.size(), file);
  if (std::fclose(file) != 0 || written != bytes.size())
    return 1;
  std::printf("chime.wav: 2 seconds, %zu bytes\n", written);
}
```

<!-- output: examples/wav_chime.out -->
```text
chime.wav: 2 seconds, 192044 bytes
```

Samples are `float`, from -1 to 1. `description` says how they are stored: 16-bit PCM
unless its `encoding` names another `vtr::audio_sample::format` (`pcm_u8`, `pcm_s16`,
`pcm_s24`, `pcm_s32`, `float32`, `float64`). `write_header` puts that in front, given the
length in frames (a frame is one sample for each channel), and `encode`, from the library
underneath, turns the samples into bytes. Link `vtr::wav`, which brings `audio_sample`
along.

## Record without knowing how long it will last

A recording is written while it happens, and a WAV header states the length. So write the
header twice: once to hold its place, and again at the end.

This one is stereo at 24 bits, which takes two more words in `description`; samples then
go left, right, left, right. `record` fills a block of 1024 and says when to stop.

<!-- example: examples/wav_record.cpp#record -->
```cpp
const wav::description format{
    .encoding = audio::format::pcm_s24, .channels = 2, .sample_rate = rate};
std::array<std::byte, 80> header; // the longest there is
const auto header_size = wav::write_header(format, 0, header);
if (!header_size || std::fwrite(header.data(), 1, *header_size, file) != *header_size)
  return 1;

std::uint64_t frames = 0;
std::array<float, 1024> samples;
std::array<std::byte, samples.size() * 3> bytes; // three bytes a sample
for (int block = 0; record(block, samples); ++block) {
  const auto size = audio::encode(format.encoding, samples, bytes, audio::clipping::hard);
  if (!size || std::fwrite(bytes.data(), 1, *size, file) != *size)
    return 1;
  frames += samples.size() / format.channels;
}

// The header again, now that the length is known.
if (!wav::write_header(format, frames, header) || std::fseek(file, 0, SEEK_SET) != 0 ||
    std::fwrite(header.data(), 1, *header_size, file) != *header_size)
  return 1;
```

<!-- output: examples/wav_record.out -->
```text
take.wav: 0.96 seconds, stereo, 24 bits
```

`clipping::hard` limits a sample beyond 1 to 1; without it, `encode` refuses the block.
Neither happens to `float32` and `float64`, which keep a louder sample as it is. When the
sound's bytes come to an odd number (8-bit, or 24-bit mono), add one zero byte at the end.
A file can hold 4 GiB, two hours of this format; `write_header` refuses more.

## Read a file you have

A meter: what the file holds, how long it plays, how loud it gets. It uses the same few
kilobytes for a jingle and for a concert.

First the header. `window()` says how many bytes the reader wants next, never more than
4096, and `feed` takes them, until `ready()`; the file then stands at the first sample.
`audio` and `wav` are short for
`vtr::audio_sample` and `vtr::wav`, whose headers the first program includes. Anything
else in front of the sound, such as a title or a cover picture, is skipped on the way.

<!-- example: examples/wav_meter.cpp#header -->
```cpp
wav::reader reader;
std::array<std::byte, 4096> bytes;
while (!reader.ready()) {
  const auto got = std::fread(bytes.data(), 1, reader.window(), file);
  const auto used = reader.feed(std::span(bytes).first(got));
  if (!used || got == 0) {
    std::printf("cannot read it: %s\n", why(used ? wav::error::truncated : used.error()));
    return 1;
  }
}
const wav::description format = reader.info();
```

Then the sound: exactly `data_bytes()` of it, which is always whole frames of
`format.frame_bytes()` each. Read it in blocks that end between
two samples; `decode` gives `float` whatever the file holds.

<!-- example: examples/wav_meter.cpp#samples -->
```cpp
std::array<float, bytes.size()> samples;
const auto sample_bytes = audio::bytes_per_sample(format.encoding);
const auto block = bytes.size() / sample_bytes * sample_bytes; // whole samples only
float peak = 0;
for (std::size_t left = reader.data_bytes(); left > 0;) {
  const auto got = std::fread(bytes.data(), 1, std::min(left, block), file);
  const auto count = audio::decode(format.encoding, std::span(bytes).first(got), samples);
  if (!count || got == 0) {
    std::puts("cannot read it: the sound is cut short or damaged");
    return 1;
  }
  for (const float sample : std::span(samples).first(*count))
    peak = std::max(peak, std::fabs(sample));
  left -= got;
}
```

Run on the recording from above:

<!-- output: examples/wav_meter.out -->
```text
2 channel(s), 96000 Hz, 24 bits, 1.0 seconds
peak -6.0 dB
```

It reads PCM of 8, 16, 24 and 32 bits, and floating point. To check what follows the
sound as well, call `resume_after_data()` and feed the rest until `complete()`.

## When it goes wrong

Any file may arrive, so every length in it is checked before it is used. A refusal is a
`wav::error`; most programs care about three of them.

<!-- example: examples/wav_meter.cpp#why -->
```cpp
const char* why(wav::error e) {
  switch (e) {
  case wav::error::signature:
    return "not a WAV file";
  case wav::error::unsupported:
    return "a WAV this program cannot play (compressed, perhaps)";
  case wav::error::truncated:
    return "the file ends too early";
  default:
    return "a damaged WAV file";
  }
}
```

The meter on an MP3 with the wrong name, and on a file cut off in its header:

<!-- output: examples/wav_refused.out -->
```text
cannot read it: not a WAV file   (exit status 1)
cannot read it: the file ends too early   (exit status 1)
```

`encode` and `decode` have errors of their own (`vtr::audio_sample::error`): a sample that
is not a number, or one beyond 1 that you did not ask to have clipped.

## Testing your program

The library never opens a file, so a test needs none: write a header and samples into a
`std::vector`, as the first program does, and feed the reader from there. Feed it one byte
at a time as well, if your source delivers pieces: the reader accepts any split.

## Where it stands

Grade: **informed demo**.

What it writes, other programs open, and what it reads, it has checked. Every program
around it is longer than it should be: a user thinks of a sound and a file, and the
library offers a header and bytes.

- `vtr::audio_sample::encode(format.encoding, sound, std::span(bytes).subspan(header))`
  breaks 1: a second library and an offset, to put samples after the header. Wanted:
  `wav::write(file, format, sound)`.
- `const auto used = reader.feed(std::span(bytes).first(got));` breaks 1: the loop around
  this line is the same in every program that reads a file. Wanted:
  `wav::reader reader(source);`.
- `const auto block = bytes.size() / sample_bytes * sample_bytes;` breaks 1: rounding that
  exists only so that a block never ends inside a sample. Wanted:
  `for (auto block : reader.samples())`.
- `return "a damaged WAV file";` breaks 2: ten kinds of refusal and no text for any.
  Wanted: `describe(used.error())`.
- `wav::write_header(format, frames, header)` breaks 4: a recorder rewrites the header by
  hand, and must know to. Wanted: a writer that does it in `finish()`.
- Held by the release check: `tests/test.cpp`.
