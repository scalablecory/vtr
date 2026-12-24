# audio-sample: sound as bytes, sound as numbers

A sound card, a pipe and a sound file all hand you bytes, in one of several formats: two
bytes a sample, or three, or one that counts silence as 128. What you want is a `float`
from -1 to 1. This library goes from the one to the other and back, for six formats, and
rounds rather than cuts.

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

using namespace vtr::audio_sample;

int main() {
  std::vector<float> tone(48000); // a second at 48 kHz, a tenth of full scale
  for (int i = 0; i < std::ssize(tone); ++i)
    tone[i] = float(0.1 * std::sin(0.0577 * i));

  const char* names[]{"pcm_u8", "pcm_s16", "pcm_s24", "pcm_s32", "float32", "float64"};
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
    std::printf("%s  %6zu bytes, ", names[int(f)], stored.size());
    if (noise > 0)
      std::printf("noise %.0f dB below the tone\n", 10 * std::log10(signal / noise));
    else
      std::puts("no noise");
  }
}
```

<!-- output: examples/sample_first.out -->
```text
pcm_u8   48000 bytes, noise 30 dB below the tone
pcm_s16   96000 bytes, noise 78 dB below the tone
pcm_s24  144000 bytes, noise 126 dB below the tone
pcm_s32  192000 bytes, noise 189 dB below the tone
float32  192000 bytes, no noise
float64  384000 bytes, no noise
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
  const auto sound = std::span(bytes).first(got);
  const auto count = audio::decode(audio::format::pcm_s16, sound, samples);
  if (!count)
    return 1; // the sound ends inside a sample
  const auto block = std::span(samples).first(*count);
  for (float& sample : block)
    sample *= 2;
  if (!audio::encode(audio::format::pcm_s16, block, sound, audio::clipping::hard) ||
      std::fwrite(sound.data(), 1, sound.size(), stdout) != sound.size())
    return 1;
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
one byte short: exit status 1
```

`decode` takes whole samples only. `fread` sees to that here: until the sound ends it
waits for a full block, wherever the pipe cuts. A socket hands over what has arrived, and
then a part of a sample at the end is yours to keep for the next round.

What you do between `decode` and `encode` is up to you; the bytes and the samples lie in
arrays of your own, and nothing is allocated. Stereo comes as left, right, left, right,
and goes through this program as it is. To shape the sound rather than its volume, put
[`audio-process`](../audio-process/USAGE.md) in that place.

## Keep a fade alive in 8 bits

Rounding turns a sound that is quieter than half a step into silence, and one that is a
little louder into a buzz. The cure is old and odd: add a little noise first. Then the
rounding goes up more often where the sound is up, and the ear finds the sound again under
an even hiss.

<!-- example: examples/sample_fade.cpp#dither -->
```cpp
// 8-bit sound in which a quiet passage stays audible: random noise of up to one step either
// way, added before rounding.
std::optional<std::vector<std::byte>> eight_bits(std::vector<float> sound) {
  static std::minstd_rand random;
  std::uniform_real_distribution<float> half_step(-0.5f / 128, 0.5f / 128);
  for (float& sample : sound)
    sample += half_step(random) + half_step(random);
  std::vector<std::byte> bytes(sound.size());
  if (!audio::encode(audio::format::pcm_u8, sound, bytes, audio::clipping::hard))
    return std::nullopt;
  return bytes;
}
```

How loud a tone still is after storing it, plain and like this:

<!-- output: examples/sample_fade.out -->
```text
 tone      plain  with dither
-20 dB    -20 dB    -20 dB
-40 dB    -41 dB    -40 dB
-50 dB   silence    -50 dB
-60 dB   silence    -60 dB
```

The same goes for 24-bit sound on its way to 16 bits, only 48 dB further down: write
`32768` for `128` and `pcm_s16` for `pcm_u8`, and make two bytes a sample.

## When it goes wrong

`encode` and `decode` look at the whole block first. Refused, they have written nothing,
and return an error, which `describe` puts into words:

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
`decode`: a file of floats can hold one.

## Testing your program

There is no device in it: an array of bytes is a recording. Feed your loop the same bytes
in pieces of other sizes, one byte too, and compare what comes out; that finds a cut
sample that it loses (`examples/sample_louder.py` does it). To test against a real file,
or to play what you made, [`wav`](../wav/USAGE.md) puts the header around these samples.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The conversions are ready to rely on. What a program wants around them, a stream that is
cut anywhere and a gentle way down to fewer bits, it writes itself.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "a sample that is split between two calls" breaks 4: each program that reads a socket
  keeps the odd byte itself. Wanted: a decoder that holds the part of a sample until the
  rest comes, `decoder.feed(bytes)`.
- `sample += half_step(random) + half_step(random);` breaks 4: each program that goes
  down to 16 bits or 8 wants dither, and writes it itself. Wanted:
  `encode(format, sound, bytes, dither)`.
- `const char* names[]{"pcm_u8", "pcm_s16", "pcm_s24", "pcm_s32", "float32", "float64"};`
  breaks 2: a format cannot say its name. Wanted: `name(f)`.
- Held by the release check: `tests/test.cpp`.
