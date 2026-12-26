# audio-sample: sound as bytes, sound as numbers

A sound card, a pipe and a sound file all hand you bytes, in one of several formats: two
bytes a sample, or three, or one that counts silence as 128. What you want is a `float`
from -1 to 1. This library goes from the one to the other and back, for six formats, and
rounds rather than cuts. For a WAV file, [`wav`](../wav/USAGE.md) does it for you; to
change the sound in between, take [`audio`](../audio/USAGE.md).

Going back is where sound gets lost. Here is a tone that fades out, and the same tone in
8 bits:

![A fading tone; in 8 bits it turns into steps and then into
silence](examples/sample_picture.svg)

## A first program

Which format is good enough? Store a tone in each, read it back, and measure the
difference.

<!-- example: examples/sample_first.cpp -->
```cpp
// Stores a quiet tone in each sample format, and measures what comes back.
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/audio_sample/name.hpp>

using namespace vtr::audio_sample;

int main() {
  std::vector<float> tone(48000); // a second at 48 kHz, a tenth of full scale
  for (int i = 0; i < std::ssize(tone); ++i)
    tone[i] = float(0.1 * std::sin(0.0577 * i));

  for (const format f : {format::pcm_u8, format::pcm_s16, format::pcm_s24, format::pcm_s32,
                         format::float32, format::float64}) {
    std::vector<std::byte> stored(tone.size() * bytes_per_sample(f));
    std::vector<float> back(tone.size());
    if (!encode(f, tone, stored) || !decode(f, stored, back))
      return 1;

    double signal = 0, noise = 0;
    for (int i = 0; i < std::ssize(tone); ++i) {
      signal += double(tone[i]) * tone[i];
      noise += std::pow(double(back[i]) - tone[i], 2);
    }
    std::printf("%-12s  %6zu bytes, ", name(f), stored.size());
    if (noise > 0)
      std::printf("noise %.0f dB below the tone\n", 10 * std::log10(signal / noise));
    else
      std::puts("no noise");
  }
}
```

<!-- output: examples/sample_first.out -->
```text
8 bits         48000 bytes, noise 30 dB below the tone
16 bits        96000 bytes, noise 78 dB below the tone
24 bits       144000 bytes, noise 126 dB below the tone
32 bits       192000 bytes, noise 189 dB below the tone
32-bit float  192000 bytes, no noise
64-bit float  384000 bytes, no noise
```

These six are the formats there are, each with its low byte first; 24 bits are three
bytes. The last two keep a `float` as it was. In 8, 16 and 24 bits the noise stays where
it is, so a tone ten times as loud stands 20 dB further above it. `encode` and `decode`
return a `std::expected`: how many bytes or samples they wrote, or an `error`. Link
`vtr::audio-sample`.

(`examples/sample_picture.cpp` draws the picture above, with the same two calls.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Change a sound on its way through a pipe

This program makes 16-bit sound twice as loud, between a recorder and a player. On Linux:
`arecord -t raw -f S16_LE -r 48000 | sample_louder | aplay -t raw -f S16_LE -r 48000`.
`audio` is short for `vtr::audio_sample`.

<!-- example: examples/sample_louder.cpp#louder -->
```cpp
std::array<std::byte, 4096> bytes;
std::array<float, bytes.size() / 2> samples;
while (const auto got = std::fread(bytes.data(), 1, bytes.size(), stdin)) {
  const auto sound = std::span(bytes).first(got - got % 2); // whole samples
  const auto count = audio::decode(audio::format::pcm_s16, sound, samples);
  if (!count)
    return 1;
  const auto block = std::span(samples).first(*count);
  for (float& sample : block)
    sample *= 2;
  if (!audio::encode(audio::format::pcm_s16, block, sound, audio::clipping::hard) ||
      std::fwrite(sound.data(), 1, sound.size(), stdout) != sound.size())
    return std::perror("writing"), 1;
  if (got % 2 != 0) // `fread` gives less than it was asked for only at the end
    return std::fputs("the sound ends inside a sample\n", stderr), 1;
}
```

Twice as loud can be too loud: `clipping::hard` holds a sample at the loudest value there
is. Six samples go in; then the same six in two pieces, cut inside a sample; then a sound
that ends inside one, which the program refuses.

<!-- output: examples/sample_louder.out -->
```text
in            0 100 -100 12000 20000 -20000
out           0 200 -200 24000 32767 -32768
cut at byte 3 0 200 -200 24000 32767 -32768
one byte short: 0 200 -200 24000 32767   exit status 1
```

What you do between `decode` and `encode` is up to you; the bytes and the samples lie in
arrays of your own, and nothing is allocated. Stereo comes as left, right, left, right,
and goes through this program as it is.

## Take pieces of any size, and go down to 8 bits

`decode` takes whole samples. A socket hands over what has arrived, and that ends where it
likes. A `decoder` keeps the part of a sample until the rest of it comes.

And rounding to few bits turns a quiet passage into a buzz, and then into silence. The
cure is old and odd: a little noise before the rounding. Then the rounding goes up more
often where the sound is up, and the ear finds the sound again under an even hiss. That is
`dither`. `samples` is short for `vtr::audio_sample`.

<!-- example: examples/sample_pipe.cpp#pipe -->
```cpp
samples::decoder in(samples::format::pcm_s24); // keeps the part of a sample
samples::dither noise;
std::array<std::byte, 1000> piece; // 333 samples and a third
std::array<float, 334> sound;
std::array<std::byte, 334> small;
while (const auto got = std::fread(piece.data(), 1, piece.size(), stdin)) {
  const auto block = in.feed(std::span(piece).first(got), sound);
  if (!block) {
    std::fprintf(stderr, "%s\n", describe(block.error()));
    return 1;
  }
  const auto done = encode(samples::format::pcm_u8, *block, small, noise);
  if (!done || std::fwrite(small.data(), 1, done->bytes, stdout) != done->bytes)
    return std::perror("writing"), 1;
}
if (in.pending() > 0) {
  std::fputs("the sound ended inside a sample\n", stderr);
  return 1;
}
```

A tone so quiet that 8 bits have no step for it goes in, in pieces of 1000 bytes. It
comes out as loud as it was:

<!-- output: examples/sample_pipe.out -->
```text
in   -54 dB in 24 bits
out  -54 dB in 8 bits, 60000 samples, exit status 0
one byte short: exit status 1, the sound ended inside a sample
```

(On Windows a program's pipes are text until it says otherwise; the whole example does.)

One `decoder` and one `dither` belong to one sound, from its first piece to its last. No
sample is refused here: one that is no number becomes silence, one that is too loud is
held at the loudest, and `replaced()` and `clipped` count them. A 16-bit sound that nobody
changed comes out with the bits it had: the noise begins with the first sample that does
not fit.

How loud a tone still is in 8 bits, without the noise and with it:

<!-- example: examples/sample_fade.cpp#dither -->
```cpp
std::vector<std::byte> plain(tone.size()), dithered(tone.size());
audio::dither noise; // one for each sound, from its first block to its last
if (!encode(audio::format::pcm_u8, tone, plain) ||
    !encode(audio::format::pcm_u8, tone, dithered, noise))
  return 1;
```

<!-- output: examples/sample_fade.out -->
```text
 tone      plain  with dither
-20 dB    -20 dB    -20 dB
-40 dB    -41 dB    -40 dB
-50 dB   silence    -50 dB
-60 dB   silence    -60 dB
```

## When it goes wrong

`decode`, and `encode` without a `dither`, look at the whole block first. Refused, they
have written nothing, and return an error, which `describe` puts into words:

<!-- example: examples/sample_refused.cpp#why -->
```cpp
const auto show = [](const char* what, const auto& result) {
  std::printf("%-18s %s\n", what, result ? "fine" : describe(result.error()));
};
show("a sample of 1.2", audio::encode(pcm_s16, std::array{0.5f, 1.2f}, bytes));
show("  as float32", audio::encode(float32, std::array{0.5f, 1.2f}, bytes));
show("a sample of 0/0", audio::encode(pcm_s16, std::array{0.5f, std::nanf("")}, bytes));
show("5 bytes of 16 bit", audio::decode(pcm_s16, std::span(bytes).first(5), samples));
show("5 samples into 8", audio::encode(pcm_s16, std::array<float, 5>{}, bytes));
```

<!-- output: examples/sample_refused.out -->
```text
a sample of 1.2    a sample is too loud for this format
  as float32       fine
a sample of 0/0    a sample is infinite, or not a number
5 bytes of 16 bit  the sound ends inside a sample
5 samples into 8   there is no room for every sample
```

A sample above 1 or below -1 is refused unless you say `clipping::hard`, so that a loud
passage is not flattened behind your back. The two float formats store it as it is. A
sample that is infinite or not a number is refused in all six, by `encode` and by
`decode`: a file of floats can hold one. A live sound cannot stop for that; for it there
are `decoder` and `dither`, which go on and count.

## Testing your program

There is no device in it: an array of bytes is a recording. Feed your loop the same bytes
in pieces of other sizes, one byte too, and compare what comes out
(`examples/sample_louder.py` does it). To test against a real file, or to play what you
made, [`wav`](../wav/USAGE.md) puts the header around these samples.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It turns bytes into samples and back, whole or in pieces, and goes down to few bits as it
should be done. Bytes with the high one first, and formats such as A-law, are not in it.

- Held by the release check: `tests/test.cpp`.
