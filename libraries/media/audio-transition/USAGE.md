# audio-transition: change the sound without a click

Someone presses "bass boost" in the middle of a song. Swap one effect for the other, and
the speaker jumps: a click. This library plays both for a moment, fades from the old one
to the new one, and then lets the old one go. If the listener thinks better of it halfway,
it can go back from where it is.

![A tone at the moment of a change: with a jump when changed at once, and growing smoothly
when faded](examples/change_picture.svg)

## A first program

From a dark sound to a bright one, during a note.

<!-- example: examples/change_first.cpp -->
```cpp
// A listener switches from a dark sound to a bright one, in the middle of a note. The
// change takes a hundredth of a second, and does not click.
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/filter_design/design.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;

// An effect that can take part in a change: it hands out doubles.
using bank = audio::basic_cascade<audio::no_stage, double>;

int main() {
  const int rate = 48000; // samples a second
  const auto less = vtr::filter_design::peaking(rate, 3000, 0.4, -18),
             more = vtr::filter_design::peaking(rate, 3000, 0.4, 9);
  if (!less || !more)
    return 1;

  bank dark, bright;
  std::array<audio::section_state, 1> dark_state, bright_state;
  std::array<double, 1> dark_scratch, bright_scratch;
  if (!dark.bind({&*less, 1}, 1, {dark_state, dark_scratch}) ||
      !bright.bind({&*more, 1}, 1, {bright_state, bright_scratch}))
    return 1;

  change::processor<bank> player;
  std::array<double, 1> from, to; // a sample for each channel
  if (!player.bind(dark, 1, {from, to}))
    return 1;

  std::vector<float> note(rate / 2);
  for (int i = 0; i < std::ssize(note); ++i)
    note[i] = float(0.2 * std::sin(0.03 * i) + 0.1 * std::sin(0.42 * i));

  for (std::size_t at = 0; at < note.size(); at += 1000) {
    const auto block = std::span(note).subspan(at, 1000);
    if (at == 12000) { // the listener presses the button
      if (!player.transition_to(bright, {.fade_frames = 480, .warmup_frames = 480}))
        return 1;
      std::puts("0.25 s: changing");
    }
    if (player.process(block, block).why == audio::reason::failed)
      return 1;
    if (at == 12000 && player.active_bank() == &bright)
      std::printf("%.2f s: bright\n", double(at + 1000) / rate);
  }
}
```

<!-- output: examples/change_first.out -->
```text
0.25 s: changing
0.27 s: bright
```

Both effects are set up beforehand, as [`audio-process`](../audio-process/USAGE.md) shows,
in the kind that hands out `double`. `player` plays the one it was bound to.
`transition_to` starts the change and returns at once; the sound that follows carries it
out. The new effect first runs for 480 samples unheard, so that its filter has settled
(one that works on the deepest bass needs longer), and then comes in over 480 more.
`active_bank` is the old effect until the change has ended, and then the new one.

The 1 in both `bind` calls is the number of channels. For stereo it is 2, and each array
has twice the entries.

The player refers to the effects, their filters and all the arrays, so these live as long
as it does. Leave an effect alone while it is the `active_bank` or the `target_bank`. The
second is null again after the `process` call in which the change ended, and that may be
in the middle of a block.

Link `vtr::audio-transition`, and `vtr::filter-design` for the filters.
(`examples/change_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Switch among many sounds

Only two effects run at a time, whatever the number of sounds to choose from: set up the
one that is not heard, and change to it. This class does that, for one channel and a
filter that somebody else designs. `audio` and `change` are the names from the first
program.

<!-- example: examples/change_many.cpp#player -->
```cpp
class player {
  using bank = audio::basic_cascade<audio::no_stage, double>;
  struct slot {
    bank effect;
    std::array<audio::section_coefficients, 1> filter;
    std::array<audio::section_state, 1> state;
    std::array<double, 1> scratch;
  };
  std::array<slot, 2> slots;
  std::array<double, 1> from, to;
  change::processor<bank> sound;

public:
  // Goes to another sound: false while a change is still under way, and for a filter that
  // cannot be used.
  bool choose(const audio::section_coefficients& filter) {
    if (sound.target_bank())
      return false;
    slot& next = sound.active_bank() == &slots[0].effect ? slots[1] : slots[0];
    next.effect.unbind();
    next.filter = {filter};
    if (!next.effect.bind(next.filter, 1, {next.state, next.scratch}))
      return false;
    if (!sound.active_bank())
      return sound.bind(next.effect, 1, {from, to}).has_value();
    return sound.transition_to(next.effect, {.fade_frames = 480, .warmup_frames = 480}).has_value();
  }
  bool play(std::span<float> block) {
    return sound.process(block, block).why != audio::reason::failed;
  }
};
```

Four presses, as fast as the blocks come, each asked again until it is taken:

<!-- output: examples/change_many.out -->
```text
block 1: flat
block 2: warm
block 4: voice
block 6: soft
2 times it was too early
```

One change ends before the next begins, here after two blocks of 480 samples. A program
that would rather skip the sounds in between keeps only the newest wish and asks for that.

## Go back halfway

`cancel` turns a fade around, from the weight that it has reached. Here the new effect is
silence, so the numbers show how much of the old one there is:

<!-- example: examples/change_mind.cpp#cancel -->
```cpp
if (!player.transition_to(silence, {.fade_frames = 11}) || !play(6)) // half of the fade
  return 1;
if (!player.cancel(6) || !play(8)) // and back, in 6 frames
  return 1;
```

<!-- output: examples/change_mind.out -->
```text
1.0 0.9 0.8 0.7 0.6 0.5 0.5 0.6 0.7 0.8 0.9 1.0 1.0 1.0
the sound is back
```

Before the fade begins, while the new effect still runs unheard, `cancel` ends the change
on the spot.

## When it goes wrong

A change that cannot be made is refused, and the sound goes on as it was. `describe` has
the reason in words:

<!-- example: examples/change_refused.cpp#ask -->
```cpp
const auto ask = [&](const char* what, bank& target) {
  const auto answer = player.transition_to(target, {.fade_frames = 100});
  std::printf("%-22s %s\n", what,
              !answer                                   ? describe(answer.error())
              : *answer == change::admission::unchanged ? "sounds the same: nothing to do"
                                                        : "changing");
};
```

<!-- output: examples/change_refused.out -->
```text
one without filters    the new effect is not set up, or for other channels
the same settings      sounds the same: nothing to do
half as loud           changing
once more              another change is under way
```

`transition_to` answers `unchanged` for an effect with the same settings: the old one
plays on, and the new one is not used, so you may set it up for something else. `process`
stops for good when an effect fails or a sample is no number; `last_fault` says where and
why, and `reset` starts the active effect from silence.

Two sounds that are each below full scale stay below it in a fade between them. Two that
are out of step can cancel each other for that moment: a dip, not a click.

## Testing your program

Let two effects be plain numbers, as in the last program: one that passes everything and
one that is silent. Then the output is the fade itself, and a test compares it with the
numbers that you expect. The result does not depend on how the sound is cut into blocks,
only on the frame at which you ask.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The change itself is right, also when it is stopped halfway, and nothing in it allocates
or waits. What a player wants to say is one line, and it takes a class to say it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `slot& next = sound.active_bank() == &slots[0].effect ? slots[1] : slots[0];` breaks 1:
  every player with a button needs this pair, and writes it again. Wanted:
  `player.play(filters)`, with both effects inside.
- `if (sound.target_bank())` breaks 4: a press during a fade is lost unless the program
  keeps it. Wanted: a wish that waits, and the last one wins.
- `using bank = audio::basic_cascade<audio::no_stage, double>;` breaks 2: a type to be
  copied from an example. Wanted: `audio::cascade` taken as it is.
- "concurrent mutation, equal-power fades" breaks 3: between two different songs a
  straight fade dips in the middle. Wanted: `.shape = fade::equal_power`.
- Held by the release check: `tests/test.cpp`.
