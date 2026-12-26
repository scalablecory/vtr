# audio-transition: change the sound without a click

Someone presses "bass boost" in the middle of a song. Swap one effect for the other, and
the speaker jumps: a click. This library plays both for a moment, fades from the old one
to the new one, and then lets the old one go. If the listener presses again halfway, the
last wish wins.

![A tone at the moment of a change: with a jump when changed at once, and growing smoothly
when faded](examples/change_picture.svg)

**Look at [`audio`](../audio/USAGE.md) first:** its `chain` does this for effects by name,
in units. Its `player` fades between recordings. This library is for a program that has
its own filters, or effects that `audio` does not know, or no room for a chain.

## A first program

Give it a song, and listen to what it writes: two seconds dark, two seconds bright, and so
on.

<!-- example: examples/change_first.cpp -->
```cpp
// Plays a song through two sounds by turns, a dark and a bright one, two seconds each, as if
// somebody pressed a button: change_first song.wav changed.wav
#include <algorithm>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) try {
  if (argc != 3) {
    std::puts("usage: change_first FROM.wav TO.wav");
    return 1;
  }
  auto song = wav::open(argv[1]);
  if (!song || song->channels() != 2) {
    std::printf("%s: %s\n", argv[1], song ? "not in stereo" : describe(song.error()));
    return 1;
  }
  const auto dark = vtr::filter_design::peaking(song->rate(), 3000, 0.4, -18),
             bright = vtr::filter_design::peaking(song->rate(), 3000, 0.4, 9);
  if (!dark || !bright) { // below 6000 samples a second there is no such pitch
    std::printf("%s: %s\n", argv[1], describe((dark ? bright : dark).error()));
    return 1;
  }

  vtr::audio_transition::switcher<1, 2> player; // one filter, two channels
  const auto two_seconds = 2 * 2 * static_cast<std::size_t>(song->rate());
  std::size_t until_press = 0; // samples
  int presses = 0;
  const auto change = [&](std::span<float> block) {
    while (!block.empty()) {
      if (until_press == 0) { // somebody presses the button
        const bool to_dark = presses % 2 == 0;
        if (const auto done = player.play({to_dark ? *dark : *bright}); !done)
          throw std::runtime_error(describe(done.error()));
        std::printf("%d s: %s\n", 2 * presses++, to_dark ? "dark" : "bright");
        until_press = two_seconds;
      }
      const auto now = block.first(std::min(until_press, block.size()));
      if (const auto done = player.process(now); !done)
        throw std::runtime_error(describe(done.error().code));
      until_press -= now.size();
      block = block.subspan(now.size());
    }
  };

  const auto saved = wav::save(argv[2], *song, {.format = song->info().encoding}, change);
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
} catch (const std::exception& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
```

<!-- output: examples/change_first.out -->
```text
$ ./change_first song.wav changed.wav
0 s: dark
2 s: bright
largest step from one sample to the next
  while dark, while bright  0.006, 0.089
  during the change         0.089
  changed at once           0.275
$ ./change_first song.wav ./song.wav
./song.wav: this is the file that is being read: write to another one, and rename it then
$ ./change_first voice.wav changed.wav
voice.wav: not in stereo
```

The numbers come from a song with a bright tone of 3000 Hz, and the button is pressed
where that tone is at its highest. A click would be a step that the sound itself does not
have.

A `switcher` holds two effects, and all the memory that they need: here one filter, in
stereo; `switcher<3, 1>` has three filters, for one channel. The first `play` is heard at
once. Each later one is faded to: the new filter first runs unheard until it has settled,
and then comes in over 480 samples. How long it needs, the switcher works out from the
filter: here half a millisecond, for the deepest bass a tenth of a second, and never more
than 480000 samples. `process` changes a block in place, and nothing in it allocates,
waits or throws.

A switcher takes the length of the fade when it is made, and also a `strength` and a `gain`,
for how much of the effect is heard, and how loud.

In a player, `process` is called by whatever feeds the sound card, and `play` by the same
thread, between two blocks. A sample that is no number stops `process` until `reset`; out
of a WAV file `wav` gives silence for one.

Link `vtr::audio-transition`, `vtr::filter-design` for the filters, and `vtr::wav` for the
files.
(`examples/change_picture.cpp` draws the picture.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Let them press as fast as they like

A radio with four sounds, and somebody who presses all four buttons, one right after the
other.

<!-- example: examples/change_many.cpp#press -->
```cpp
vtr::audio_transition::switcher<1, 1> radio;
const auto press = [&](int button) {
  const auto& [name, hz, db] = buttons[button];
  const auto filter = vtr::filter_design::peaking(rate, hz, 0.7, db);
  return filter && radio.play({*filter});
};
```

How loud a tone of 2500 Hz is, which the last button makes 12 dB softer:

<!-- output: examples/change_many.out -->
```text
 0 ms flat     0.0 dB
 5 ms warm     0.0 dB  changing
10 ms voice    0.0 dB  changing
15 ms soft     0.0 dB  changing
20 ms          0.1 dB  changing
25 ms          0.1 dB  changing
30 ms         -2.2 dB  changing
35 ms         -8.4 dB
40 ms        -12.0 dB
45 ms        -12.0 dB
50 ms        -12.0 dB
55 ms        -12.0 dB
```

`warm` was on its way when `voice` came, and `voice` still waited when `soft` came: it is
never heard. The program asks nothing and keeps nothing.

## Fade between two things that have nothing in common

Two versions of one sound go hand in hand, and a straight fade keeps them as loud as they
are. Two that have nothing to do with each other dip in the middle: here a filter that
passes only the bass and one that passes only the treble. A third argument chooses the
fade, `shape::linear`, which is what you get, or `shape::equal_power`:

<!-- example: examples/change_apart.cpp#shape -->
```cpp
change::switcher<1, 1, Shape> radio({.fade_frames = 2 * 48000}); // two seconds
```

<!-- output: examples/change_apart.out -->
```text
half way, straight:    -3.2 dB
half way, equal power:  0.2 dB
```

For two like sounds, equal power is the wrong one: they would be 3 dB too loud there.

## Go back halfway

Under the switcher works a `processor`. It fades between two effects that *you* hold: with
stages of your own, or set up long before. And it can turn around. `cancel` goes back from
the weight that the fade has reached. Here the new effect is silence, so the numbers show
how much of the old one there is:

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

The processor refers to the effects, their filters and all the arrays, so these live as long
as it does. Leave an effect alone while it is the `active_bank` or the `target_bank`. The
second is null again after the `process` call in which the change ended.

## When it goes wrong

A change that cannot be made is refused, and the sound goes on as it was. `describe` has
the reason in words, here for a processor:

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

A switcher refuses a filter that would grow without end, or that is no number. It has no
"another change is under way", because it waits.

`process` stops for good when an effect fails or a sample is no number: each later call
says the same, until `reset` starts the active effect from silence.

Two sounds that are each below full scale stay below it in a straight fade between them. Two
that are out of step can cancel each other for that moment: a dip, not a click.

## Testing your program

Let two effects be plain numbers, as in the last two programs: one that passes everything
and one that is silent. Then the output is the fade itself, and a test compares it with the
numbers that you expect. The result does not depend on how the sound is cut into blocks,
only on the frame at which you ask.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A button that changes the sound is one line, and it does not click. What is left is in the
corners.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A failed `process` is sticky until `reset`" breaks 5: one bad sample silences the radio
  for good. Wanted: the sample silenced and counted, as in `audio`.
- Held by the release check: `tests/test.cpp`.
