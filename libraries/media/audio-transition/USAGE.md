# audio-transition: change the sound without a click

Someone presses "bass boost" in the middle of a song. Swap one effect for the other, and
the speaker jumps: a click. This library plays both for a moment, fades from the old one
to the new one, and then lets the old one go. If the listener presses again halfway, the
last wish wins.

![A tone at the moment of a change: with a jump when changed at once, and growing smoothly
when faded](examples/change_picture.svg)

**Look at [`audio`](../audio/USAGE.md) first:** its `chain` does this for effects by name,
in units, and knows how long each filter needs to settle. Its `player` fades between
recordings. This library is for a program that has its own filters, or effects that `audio`
does not know, or no room for a chain.

## A first program

From a dark sound to a bright one, during a note.

<!-- example: examples/change_first.cpp -->
```cpp
// A listener switches from a dark sound to a bright one, in the middle of a note. The
// change takes a hundredth of a second, and does not click.
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_transition/switcher.hpp>
#include <vtr/filter_design/design.hpp>

int main() {
  const int rate = 48000; // samples a second
  const auto dark = vtr::filter_design::peaking(rate, 3000, 0.4, -18),
             bright = vtr::filter_design::peaking(rate, 3000, 0.4, 9);
  if (!dark || !bright)
    return 1;

  vtr::audio_transition::switcher<1, 1> player; // one filter, one channel
  if (!player.play({*dark}))
    return 1;

  std::vector<float> note(rate / 2);
  for (int i = 0; i < std::ssize(note); ++i)
    note[i] = float(0.2 * std::sin(0.03 * i) + 0.1 * std::sin(0.42 * i));

  for (std::size_t at = 0; at < note.size(); at += 1000) {
    if (at == 12000) { // the listener presses the button
      if (!player.play({*bright}))
        return 1;
      std::puts("0.25 s: changing");
    }
    if (!player.process(std::span(note).subspan(at, 1000)))
      return 1;
    if (at == 12000 && !player.changing())
      std::printf("%.2f s: bright\n", double(at + 1000) / rate);
  }
}
```

<!-- output: examples/change_first.out -->
```text
0.25 s: changing
0.27 s: bright
```

A `switcher` holds two effects, and all the memory that they need: here one filter for one
channel; `switcher<3, 2>` has three filters, in stereo. The first `play` is heard at once.
Each later one is faded to: the new filter first runs for 480 samples unheard, so that it
has settled, and then comes in over 480 more. `process` changes a block in place, and
nothing in it allocates, waits or throws.

A filter that works on the deepest bass needs longer to settle: a switcher takes both times
when it is made, and also a `strength` and a `gain`, for how much of the effect is heard,
and how loud.

Link `vtr::audio-transition`, and `vtr::filter-design` for the filters.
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
30 ms          0.1 dB  changing
35 ms         -0.2 dB  changing
40 ms         -4.1 dB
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
// Two seconds of fade, after a tenth of a second for the filter to settle.
change::switcher<1, 1, Shape> radio(
    {.change = {.fade_frames = 2 * 48000 + 1, .warmup_frames = 4800}});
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
- `{.change = {.fade_frames = 2 * 48000 + 1, .warmup_frames = 4800}});` breaks 3: the
  filter knows how long it needs, and the program works it out. Wanted: a warmup that comes
  from the filter.
- Held by the release check: `tests/test.cpp`.
