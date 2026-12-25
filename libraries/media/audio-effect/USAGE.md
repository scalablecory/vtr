# audio-effect: an effect with knobs, turned while it plays

You have a sound that you like, more bass and a gentle hand on the loud parts, and now
somebody is to turn it while the music plays. The music runs on a thread that must not wait,
and the knobs are in a window on another. This library is what lies between them.

**Without knobs you need nothing of this:** [`audio`](../audio/USAGE.md)'s `chain` plays an
effect. **For an effect on everything that Windows plays**, write the effect as here and go on
with [`audio-effect-windows`](../../../hal/windows/audio-effect-windows/USAGE.md).

## A first program

The knobs are the fields of a struct, each with a name and, for a number, two stops.
`effects()` says what they do. One thread plays, and another turns.

<!-- example: examples/audio_effect_first.cpp -->
```cpp
// An effect with two knobs, at work in a player of one's own: one thread plays, and another
// turns.
#include <cmath>
#include <cstdio>
#include <span>
#include <thread>
#include <tuple>
#include <vector>
#include <vtr/audio_effect/effect.hpp>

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

namespace {
double loudest(std::span<const float> block) {
  float most = 0;
  for (const float sample : block)
    most = std::fmax(most, std::fabs(sample));
  return 20 * std::log10(most);
}
// A second of a soft, deep tone, as a sound card would ask for it. The last blocks' level.
double play(audio_effect::running<warm>& effect) {
  double level = 0;
  std::vector<float> block(2 * 480);
  for (int n = 0, frame = 0; n < 100; ++n) {
    for (std::size_t i = 0; i < block.size(); i += 2, ++frame)
      block[i] = block[i + 1] = 0.02F * std::sin(0.0065449847F * static_cast<float>(frame % 960));
    effect.process(block);
    if (n >= 90)
      level = n == 90 ? loudest(block) : std::fmax(level, loudest(block));
  }
  return level;
}
void show(const char* what, double level) { std::printf("%-20s %5.1f dB\n", what, level); }
} // namespace

int main() {
  audio_effect::running<warm> effect({.rate = 48000, .channels = 2});
  show("as it begins", play(effect));

  std::thread hand([&] { (void)effect.turn({.knobs = {.bass = 12}}); });
  hand.join();
  show("more bass", play(effect));

  (void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5});
  show("half as strong", play(effect));

  (void)effect.turn({.knobs = {.bass = 12}, .strength = 0.5, .on = false});
  show("off", play(effect));

  const audio_effect::running<warm> cinema({.rate = 48000, .channels = 16});
  if (const auto* why = cinema.refused())
    std::printf("in a cinema: %s\n", describe(*why));
}
```

<!-- output: examples/audio_effect_first.out -->
```text
as it begins         -28.1 dB
more bass            -22.2 dB
half as strong       -26.3 dB
off                  -34.0 dB
in a cinema: this sound has 16 channels, and there is room for 8
```

- **`process` is for the audio thread.** It changes a block in place, allocates nothing and
  waits for nothing. **`turn` is for one other thread:** it sets all knobs together, and they
  are heard from the next block on.
- **Strength and off come with every effect.** Off leaves the strength as it is.
- **Beyond its stop a knob stands at the stop.**
- **A sound that the effect cannot take passes unchanged,** and `refused()` says why.
- **A sample that cannot be sound is silence:** one that is no number, or beyond 64, where 1
  is full scale. Otherwise a single wrong one would ring in a filter for seconds.

The `id` is for a system that stores the settings; `uuidgen` makes one. Link
`vtr::audio-effect`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Sliders in a window, and a file of settings

A window that shows any effect asks it for its knobs, and a file of settings knows them by
name:

<!-- example: examples/audio_effect_by_name.cpp#names -->
```cpp
void show(const speech& now) {
  for (const auto& knob : speech::knobs) {
    std::cout << knob.name << ": " << knob.get(now);
    if (knob.number != nullptr) // and otherwise a switch, 0 or 1
      std::cout << ", from " << knob.least << " to " << knob.most;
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

`put` keeps a number between its stops, so a file that somebody changed by hand does no harm.
Give the result to `turn`, as above.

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

No sound card is needed: `process` takes a block that you made, and the same blocks give the
same samples however they are cut. The program above measures the last blocks of a tone. Turn
a knob between two calls of `process`, on one thread, and the test always does the same.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

An effect is one struct, and it can be turned from a window or by a system's settings. What
is missing is a knob that chooses among names.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Knobs that are neither a number nor a switch, such as a choice among names" breaks 4: a
  listener who picks "film" or "music" is a common wish. Wanted: a knob over an `enum`.
- `audio_effect::knobs(&warm::bass, "bass", 0, 12, &warm::gentle, "gentle");` breaks 1: each
  name is written twice. Wanted: the field's own name, once C++26's reflection has it.
