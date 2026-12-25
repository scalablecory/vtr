# gain-curve: how much to turn a loud sound down

The whisper is lost and the shout hurts. A compressor turns down what is loud and leaves
what is quiet alone, and what it does is one curve: this loud in, that loud out. This
library is that curve. It answers a single question, "how much, at this level?", and
leaves the listening and the turning to your program. For the whole compressor in one
line, take [`audio`](../audio/USAGE.md); this is for a loop of your own, and for what is no
sound at all, such as the brightness of a lamp.

![Loudness in and out for a gentle, a firm and a limiting
curve](examples/curve_picture.svg)

## A first program

The three curves above, in numbers.

<!-- example: examples/curve_first.cpp -->
```cpp
// How loud a sound comes out of three compressor settings, for how loud it went in.
#include <cstdio>
#include <vtr/gain_curve/compression.hpp>

using namespace vtr::gain_curve;

int main() {
  const compression gentle{.threshold_db = -30, .ratio = 2, .knee_db = 12, .range_db = 60};
  const compression firm{.threshold_db = -24, .ratio = 4, .knee_db = 6, .range_db = 60};
  const compression limiter{.threshold_db = -10, .ratio = 50, .knee_db = 0, .range_db = 60};

  std::puts("   in  gentle    firm  limiter");
  for (double level = -48; level <= 0; level += 8) {
    std::printf("%5.0f", level);
    for (const compression& c : {gentle, firm, limiter}) {
      const auto cut = reduction(c, level); // how many dB to take off
      if (!cut)
        return 1;
      std::printf("   %5.1f", level - *cut);
    }
    std::puts("");
  }
}
```

<!-- output: examples/curve_first.out -->
```text
   in  gentle    firm  limiter
  -48   -48.0   -48.0   -48.0
  -40   -40.0   -40.0   -40.0
  -32   -32.3   -32.0   -32.0
  -24   -27.0   -24.6   -24.0
  -16   -23.0   -22.0   -16.0
   -8   -19.0   -20.0   -10.0
    0   -15.0   -18.0    -9.8
```

Well below its threshold a curve leaves a sound alone. Well above it, `ratio` says how
many decibels more in make one decibel more out: with 4, a sound that gets 8 dB louder
comes out 2 dB louder. `knee_db` is the width of the bend between the two, half of it on
either side of the threshold, and `range_db` the most it takes off. What you do not set in
a `compression` is -24 dB, 3, 6 dB and 6 dB; the last of these is small, so set `range_db`
yourself.
`reduction` returns a `std::expected`: the decibels, or an `error`. Link
`vtr::gain-curve`.

(`examples/curve_picture.cpp` draws the picture, with the same call.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Even out a voice

A recording of someone who whispers, talks and shouts. A `leveler` is a curve that gives the
factor itself, with a gain for all of it on top. It checks the settings once. `curve` is
short for `vtr::gain_curve`.

<!-- example: examples/curve_voice.cpp#prepare -->
```cpp
const auto voice =
    curve::leveler::prepare({.threshold_db = -40, .ratio = 3, .knee_db = 10, .makeup_db = 18});
if (!voice) {
  std::printf("%s\n", describe(voice.error()));
  return 1;
}
```

Then, for each tenth of a second: how loud is it, and what is it multiplied by?

<!-- example: examples/curve_voice.cpp#even_out -->
```cpp
const double before = level_db(block);
const double factor = voice->gain(before);
for (float& sample : block)
  sample *= float(factor);
```

<!-- output: examples/curve_voice.out -->
```text
              before     after
a pause      -inf dB   -inf dB
a whisper     -49 dB    -31 dB
talking       -27 dB    -18 dB
a shout        -4 dB    -10 dB
```

Whisper and shout were 45 dB apart, and are 21 dB apart now. `level_db` is this program's
own way to measure: the library takes any scale of decibels, as long as the threshold is
on the same one. The level of silence is minus infinity, and `gain` takes that as it takes
any level, one that is no number included. The pause here is silent; hiss in a real one
comes up by the 18 dB too.

A gain that jumps from one block to the next can be heard. To let it glide, put
[`signal-envelope`](../signal-envelope/USAGE.md) between the curve and the sound, or take
the compressor of `audio`, where the two are together.

## When it goes wrong

A setting that makes no curve is `invalid_parameter`: a ratio below 1, a negative knee or
range. That is all a `leveler` can say no to. `reduction` alone also refuses a level that
is infinite or not a number, and `linear`, which turns a cut into a factor, a number above
0 (`invalid_input`); `unrepresentable` needs a level near the largest `double`. `describe`
says them in words:

<!-- example: examples/curve_refused.cpp#mistakes -->
```cpp
show("the defaults, at 0 dB", curve::reduction({}, 0));
show("  without their 6 dB limit", curve::reduction({.range_db = 60}, 0));
show("a ratio of 0.5", curve::reduction({.ratio = 0.5}, 0));
show("the level of silence", curve::reduction({}, -1.0 / 0.0));
```

<!-- output: examples/curve_refused.out -->
```text
the defaults, at 0 dB      takes off 6.0 dB
  without their 6 dB limit takes off 16.0 dB
a ratio of 0.5             a setting of the curve is out of its range
the level of silence       the level is infinite or not a number, or the gain is above 0 dB
```

The last one meets you with the first pause, and is why there is a `leveler`.

## Testing your program

A curve is a function: the same level gives the same cut, and nothing is kept between two
calls. Test your settings as the first program does, with the levels that matter to you
and the numbers you expect.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The curve is right and quick (about 2 ns a level,
[measured](README.md#benchmarks) on a 2.8 GHz Haswell processor), and asks nothing of the
machine it runs on. It turns down what is loud; a gate or an expander, which turn down what
is quiet, are not in it.

- Held by the release check: `tests/test.cpp`.
