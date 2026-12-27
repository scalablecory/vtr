# audio-effect: an effect with knobs, turned while it plays

You have a sound that you like, more bass and a gentle hand on the loud parts, and now
somebody is to turn it while the music plays. The music runs on a thread that must not wait,
and the knobs are in a window on another. This library is what lies between them.

**Without knobs you need nothing of this:** [`audio`](../audio/USAGE.md)'s `chain` plays an
effect. **For an effect on everything that Windows plays**, write the effect as here and go on
with [`audio-effect-windows`](../../../hal/windows/audio-effect-windows/USAGE.md).

## A first program

The knobs are the fields of a struct, each with a name and, for a number, two stops.
`effects()` says what they do. This one goes over a recording of yours, with the bass
where you want it.

<!-- example: examples/audio_effect_first.cpp -->
```cpp
// An effect with two knobs, on a recording: audio_effect_first song.wav warm.wav 6
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/wav/file.hpp>

namespace audio = vtr::audio;
namespace audio_effect = vtr::audio_effect;
using namespace vtr::audio::literals;

struct warm {
  static constexpr audio_effect::about about{
      .id = "5a0d5c38-6d4e-4c39-8f7e-0a4f7a3f9b52", .name = "Warm", .maker = "Example"};
  double bass = 6; // decibels
  bool gentle = true;
  static constexpr auto knobs =
      audio_effect::knobs(&warm::bass, "bass", 0, 12, &warm::gentle, "gentle");

  auto effects() const {
    return std::tuple{audio::low_shelf(150_Hz, audio::decibels(bass)),
                      audio::compressor{.threshold = -20_dB, .ratio = gentle ? 2.0 : 6.0}};
  }
};

int main(int argc, char** argv) {
  char* end = nullptr;
  const double bass = argc == 4 ? std::strtod(argv[3], &end) : 0;
  if (argc != 4 || end == argv[3] || *end != '\0' || !std::isfinite(bass)) {
    std::puts("usage: audio_effect_first FROM.wav TO.wav 6 (more bass, from 0 to 12 dB)");
    return 1;
  }
  auto song = vtr::wav::open(argv[1]);
  if (!song) {
    std::printf("%s: %s\n", argv[1], describe(song.error()));
    return 1;
  }

  audio_effect::running<warm> effect(song->form(), {.knobs = {.bass = bass}});
  if (const auto* why = effect.refused()) {
    std::printf("%s: %s\n", argv[1], describe(*why));
    return 1;
  }
  const auto saved = vtr::wav::save(argv[2], *song, {.format = song->info().encoding},
                                    [&](std::span<float> block) { effect.process(block); });
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
  if (saved->cut_off) {
    std::printf("%s ends too early: this is only its beginning\n", argv[1]);
    return 1;
  }
}
```

<!-- output: examples/audio_effect_first.out -->
```text
$ ./audio_effect_first song.wav warm.wav 0
  bass -34.0 dB, voice -34.0 dB
$ ./audio_effect_first song.wav warm.wav 6
  bass -28.1 dB, voice -34.0 dB
$ ./audio_effect_first song.wav warm.wav 12
  bass -22.5 dB, voice -34.3 dB
$ ./audio_effect_first song.wav ./song.wav 6
./song.wav: this is the file that is being read: write to another one, and rename it then
$ ./audio_effect_first song.wav warm.wav more
usage: audio_effect_first FROM.wav TO.wav 6 (more bass, from 0 to 12 dB)
$ ./audio_effect_first cinema.wav warm.wav 6
cinema.wav: this sound has 16 channels, and there is room for 8
```

The levels are those of a deep and a high tone in a soft song. A `running` takes the form
of the sound, its rate and channels, and the knobs where they stand first.

- **Beyond its stop a knob stands at the stop:** 40 is 12 here.
- **A sound that the effect cannot take passes unchanged,** and `refused()` says why.
- **A sample that cannot be sound is silence:** one that is no number, or beyond 64, where
  1 is full scale. Otherwise a single wrong one would ring in a filter for seconds.

The `id` is for a system that stores the settings; `uuidgen` makes one. Link
`vtr::audio-effect`, and `vtr::wav` for the files.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Turn it while it plays

In a player one thread plays, and another turns. Here `play` stands for the sound card: it
asks for a second of a soft, deep tone, block by block, and returns how loud the end of it
is.

<!-- example: examples/audio_effect_turn.cpp#turn -->
```cpp
audio_effect::running<warm> effect({.rate = 48000, .channels = 2});
show("as it begins", play(effect));

std::thread hand([&] { (void)effect.turn({.knobs = {.bass = 12}}); });
hand.join();
show("more bass", play(effect));

(void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5});
show("half as strong", play(effect));

(void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5, .on = false});
show("off", play(effect));
```

<!-- output: examples/audio_effect_turn.out -->
```text
as it begins         -28.1 dB
more bass            -22.2 dB
half as strong       -26.3 dB
off                  -34.0 dB
```

- **`process` is for the audio thread.** It changes a block in place, allocates nothing and
  waits for nothing. **`turn` is for one other thread:** it sets all knobs together, and they
  are heard from the next block on.
- **Strength and off come with every effect.** Off leaves the strength as it is.

## Sliders in a window, and a file of settings

A window that shows any effect asks it for its knobs, and a file of settings knows them by
name:

<!-- example: examples/audio_effect_by_name.cpp#names -->
```cpp
void show(const speech& now) {
  for (const auto& knob : speech::knobs) {
    std::cout << knob.name << ": " << knob.get(now);
    if (knob.number != nullptr)
      std::cout << ", from " << knob.least << " to " << knob.most;
    else if (knob.on != nullptr)
      std::cout << ", a switch";
    for (std::size_t place = 0; place < knob.names.size(); ++place) // a choice
      std::cout << ", " << place << " is " << knob.names[place];
    std::cout << '\n';
  }
}

// Whether there is a knob of this name.
bool put(speech& now, std::string_view name, double value) {
  for (const auto& knob : speech::knobs)
    if (knob.name == name) {
      knob.put(now, value);
      return true;
    }
  return false;
}
```

A choice among names is an enumeration in the effect, and `choice` gives its values their
names. Its number is the place in that list:

<!-- example: examples/audio_effect_by_name.cpp#choice -->
```cpp
enum class place { room, train };
constexpr std::array<std::string_view, 2> place_names{"room", "train"};

struct speech {
  static constexpr audio_effect::about about{
      .id = "c1b0f7a4-0c1b-4d1f-8f52-2f7d8a1e6b33", .name = "Speech", .maker = "Example"};
  double louder = 6; // decibels
  bool even = true;
  place heard_in = place::room;
  static constexpr auto knobs =
      audio_effect::knobs(&speech::louder, "louder", 0, 12, &speech::even, "even",
                          audio_effect::choice<&speech::heard_in>("heard in", place_names));
```

`put` keeps a number between its stops and takes no choice that is not there, so a file that
somebody changed by hand does no harm. Give the result to `turn`, as above.

## When it goes wrong

- **A sentence instead of a program:** a knob that nobody would hear, two knobs of one name,
  or an `id` that is none do not compile, and the compiler prints what to do.
- **`turn` returns a reason:** this setting is not possible at this sample rate, and the old
  one plays on. `describe` has it in words.
- **`refused()` is not null:** the effect cannot take this sound at all, more than 8 channels
  for example. Turning a knob does not help then; make a new `running` for the next sound.
- **It crackles at the loudest places:** more bass makes a loud sound too loud. End
  `effects()` with `audio::limiter`.

`turn` can throw `std::bad_alloc`, and the old setting then plays on. `process` does not
throw.

## Testing your program

No sound card is needed: `process` takes a block that you made, and the same blocks give
the same samples however they are cut. [`play`](examples/audio_effect_turn.cpp) above
measures the last blocks of a tone. Turn a knob between two calls of `process`, on one
thread, and the test always does the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

An effect is one struct, and it can be turned from a window or by a system's settings. What
is missing is a list of knobs that needs no name twice.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `audio_effect::knobs(&warm::bass, "bass", 0, 12, &warm::gentle, "gentle");` breaks 1: each
  name is written twice. Wanted: the field's own name, once C++26's reflection has it.
