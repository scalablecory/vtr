# wav: sound files, written and read

You have a sound and want a file that a player opens. Or you have a file, from anyone and
of any length, and want its samples. Both are one call here, and a file that is broken
gives a sentence, not a crash.

![The sound of the first program: three bell notes, C, E and G, one after the other,
fading together](examples/wav_picture.svg)

**To read MP3, FLAC or Ogg too, look at
[libsndfile](https://libsndfile.github.io/libsndfile/) first**, or at
[dr_libs](https://github.com/mackron/dr_libs), a header for each kind of file. This
library knows WAV and nothing else. What it does better: a file that is saved takes the
old one's place only when it is whole, so a full disk costs you nothing that you had; 8
and 16 bits get dither without asking; and it runs without files, from the flash memory of
a small board. To change the sound on its way, put [`audio`](../audio/USAGE.md) beside it.

## A first program

Three bell notes, in a file you can play.

<!-- example: examples/wav_chime.cpp -->
```cpp
// Writes chime.wav: three bell notes, ready to play.
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main() {
  wav::sound chime(wav::mono(48000), 2); // two seconds of silence
  std::size_t start = 0;
  for (const double pitch : {523.25, 659.25, 783.99}) { // C, E, G
    for (std::size_t i = start; i < chime.samples.size(); ++i) {
      const double t = double(i - start) / chime.rate;
      chime.samples[i] +=
          float(0.3 * std::sin(2 * std::numbers::pi * pitch * t) * std::exp(-4 * t));
    }
    start += 9600; // the next note, 0.2 seconds later
  }

  if (const auto saved = wav::save("chime.wav", chime); !saved) {
    std::printf("chime.wav: %s\n", describe(saved.error()));
    return 1;
  }
  std::puts("chime.wav: 2 seconds");
}
```

<!-- output: examples/wav_chime.out -->
```text
chime.wav: 2 seconds
```

A `sound` is its samples, a rate and a number of channels. The samples are a
`std::vector<float>`, from -1 to 1, in stereo left, right, left, right. `mono(48000)` says
how many there are in a second. The file has 32-bit floats, which lose nothing; for a
player that knows nothing else, write
`wav::save("chime.wav", chime, {.format = wav::pcm16})`. There are `pcm8`, `pcm16`,
`pcm24`, `pcm32`, `float32` and `float64`. Link `vtr::wav`.

`wav::load("chime.wav")` gives the sound back. For a sound card or a program that wants
another rate than the file has, `wav::load("chime.wav", {.rate = 44100})` gives it at that
one.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Change a recording

Load it, change its samples, save it. This one lets the last second fade away; both names
come from the command line.

<!-- example: examples/wav_fade.cpp#change -->
```cpp
if (wav::replaces(argv[2], argv[1])) {
  std::printf("%s: %s\n", argv[2], describe(wav::file_error::same_file));
  return 1;
}
auto song = wav::load(argv[1]);
if (!song) {
  std::printf("%s: %s\n", argv[1], describe(song.error()));
  return 1;
}

// The last second, or all of a song that is shorter.
const auto second = std::size_t(song->rate) * song->channels;
const auto end = std::span(song->samples).last(std::min(second, song->samples.size()));
for (std::size_t i = 0; i < end.size(); ++i)
  end[i] *= float(end.size() - i) / float(end.size());

if (const auto saved = wav::save(argv[2], *song); !saved) {
  std::printf("%s: %s\n", argv[2], describe(saved.error()));
  return 1;
}
```

<!-- output: examples/wav_fade.out -->
```text
$ ./wav_fade song.wav faded.wav
faded.wav: 3.0 seconds
$ ./wav_fade song.wav ./song.wav
./song.wav: this is the file that is being read: write to another one, and rename it then
```

`save` would write over the recording as readily as anywhere else, since `load` is through
with the file by then. So the program asks `replaces` first. It knows the recording by
another path or a link too, and as `song.wav.part`, where a recording lies that was
stopped. To change a file in its place, leave the question out: the old file stays until
the new one is whole. **Title, artist and pictures of a file are not kept:** save a song
over the original, and they are gone.

## Record without knowing how long it will last

`create` begins a file, `write` adds a block to it, and `finish` makes it whole. `record`
fills 1024 samples from the microphone and says when to stop. `wav` is short for
`vtr::wav`.

<!-- example: examples/wav_record.cpp#record -->
```cpp
auto take = wav::create("take.wav", wav::stereo(rate), {.format = wav::pcm24});
if (!take) {
  std::printf("take.wav: %s\n", describe(take.error()));
  return 1;
}
std::array<float, 1024> samples;
for (int block = 0; record(block, samples); ++block)
  if (const auto written = take->write(samples); !written) {
    std::printf("the recording stops: %s\n", describe(written.error()));
    break;
  }
const auto saved = take->finish();
```

<!-- output: examples/wav_record.out -->
```text
take.wav: 0.96 seconds, stereo, 24 bits
```

Until `finish`, the recording lies beside its place, as `take.wav.part`. If the program or
the power fails before that, the last take is still in `take.wav`, and the new one can be
read from its `.part` up to the last block that reached the disk.

A WAV file holds 4 GiB, six hours of CD quality. `write` refuses the block that would not
fit, and `finish` keeps all before it.

## Read a file that is longer than the memory

A meter: what the file holds, how long it plays, how loud it gets. `open` reads the
header, and `each_block` gives the sound to your function, some thousand samples at a
time.

<!-- example: examples/wav_meter.cpp#blocks -->
```cpp
float peak = 0;
const auto end = file->each_block([&](std::span<const float> block) {
  for (const float sample : block)
    peak = std::max(peak, std::fabs(sample));
});
std::printf("%.2f seconds, peak %.1f dB\n", double(file->frames_read()) / file->rate(),
            20 * std::log10(double{peak}));
if (!end)
  std::printf("then it stops: %s\n", describe(end.error()));
```

Run on the recording from above:

<!-- output: examples/wav_meter.out -->
```text
2 channel(s), 96000 Hz, 24 bits
0.96 seconds, peak -6.0 dB
```

`file` has its `rate()`, its `channels()`, and in `info()` all that the header says.
`frames_promised()` is how long the sound claims to be; a header can claim anything, so
`load` does not take memory by it.

To write what you read, changed or in another format, give the file to `save`:
`wav::save("small.wav", *file, {.format = wav::pcm16})`, with a function as a fourth
argument that changes each block. [`audio`'s
guide](../audio/USAGE.md#change-a-recording-that-does-not-fit-in-memory) does that to a
concert.

## Play a chime from flash memory

A doorbell has no files. It has a chip, and in the chip lie the bytes of one. So tell
`input` how to get bytes, and it does the rest: no allocation, no operating system.

<!-- example: examples/wav_flash.cpp#flash -->
```cpp
// The flash chip, read by address.
class flash {
public:
  explicit flash(std::span<const unsigned char> all) : left_(all) {}
  // Fills the start of `room` with what comes next, and says how much; 0 at the end.
  std::expected<std::size_t, wav::file_error> read(std::span<std::byte> room) {
    const auto count = std::min(room.size(), left_.size());
    std::ranges::copy(std::as_bytes(left_.first(count)), room.begin());
    left_ = left_.subspan(count);
    return count;
  }

private:
  std::span<const unsigned char> left_;
};
```

<!-- example: examples/wav_flash.cpp#play -->
```cpp
auto bell = wav::input<flash>::open(flash(chime));
if (!bell) {
  std::printf("%s\n", describe(bell.error()));
  return 1;
}
std::array<float, 3> room; // for the loudspeaker; a real one takes some hundred
const auto end = bell->each_block(room, [](std::span<const float> block) {
  for (const float sample : block)
    std::printf("%6.2f", double(sample));
  std::puts("");
});
```

Eight samples, in rooms for three:

<!-- output: examples/wav_flash.out -->
```text
  0.00  0.50  0.99
  0.50  0.00 -0.50
 -1.00 -0.50
```

Include `<vtr/wav/input.hpp>` for this, and not `file.hpp`. For bytes that are in memory
already there is `wav::bytes_source`, and for a sound in one piece
`wav::from_bytes(bytes)` and `wav::to_bytes(sound)`. The way back is `wav::output`, with
your own `write` and `rewrite`; the second puts the lengths into the header at the end.
The lowest calls, a header without the sound, are `wav::reader` and `wav::write_header` in
`<vtr/wav/wav.hpp>`.

## When it goes wrong

Each call returns a `std::expected`, and `describe` says in words what is in the way. The
meter on six odd files, with its exit status:

<!-- output: examples/wav_odd_files.out -->
```text
an MP3, misnamed: 1  cannot read it: this is not a WAV file
compressed:       1  cannot read it: a kind of WAV file that this program does not know: is it compressed?
header cut off:   1  cannot read it: the file ends too early
sound cut off:    0  then it stops: the file ends too early
silence:          0  0.50 seconds, peak -inf dB
nothing in it:    0  0.00 seconds, peak -inf dB
```

A file that is cut off gives all that is there, and then says so: `each_block` returns
`truncated` at the end, `save` sets `cut_off` in what it returns, and `load` refuses the
file, because it has nowhere to say it. Files that a pipe or a crash left without a length
are read to their end.

A sample that is no number, which a file of floats can hold, becomes silence. One that is
too loud for its format is cut. Both are counted: `saved->clipped` is worth a look after
each file that is not of floats.

## Testing your program

`to_bytes` and `from_bytes` need no file. If your program has a source of its own, let it
give one byte at a time as well: the sound must be the same. Cut the bytes off in the
middle for the case that everyone forgets.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Save, load, record, and go through files of any length, in the six formats that programs
write. It reads no compressed WAV file and none over 4 GiB, and does not keep titles.

- Held by the release check: `tests/test.cpp`.
