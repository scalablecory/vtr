# gain-curve: how much to turn a loud sound down

The whisper is lost and the shout hurts. A compressor turns down what is loud and leaves
what is quiet alone, and what it does is one curve: this loud in, that loud out. This
library is that curve. It answers a single question, "how many decibels off, at this
level?", and leaves the listening and the turning to your program.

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
either side of the threshold, and `range_db` the most it takes off. What you do not set is
-24 dB, 3, 6 dB and 6 dB; the last of these is small, so set `range_db` yourself.
`reduction` returns a `std::expected`: the decibels, or an `error`. Link
`vtr::gain-curve`.

(`examples/curve_picture.cpp` draws the picture, with the same call.)

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Even out a voice

A recording of someone who whispers, talks and shouts. The program calls the same curve
again and again, so it checks the settings once and keeps the result. `curve` is short for
`vtr::gain_curve`.

<!-- example: examples/curve_voice.cpp#prepare -->
```cpp
const auto voice = curve::prepared_compression::prepare(
    {.threshold_db = -40, .ratio = 3, .knee_db = 10, .range_db = 40});
if (!voice) {
  std::puts("these settings make no curve");
  return 1;
}
```

Then, for each tenth of a second: how loud is it, how much must go, and what is that as a
factor? `linear` turns decibels into the factor. It is made for cuts, so it takes 0 or a
negative number, and the makeup gain is a formula beside it.

<!-- example: examples/curve_voice.cpp#even_out -->
```cpp
// Loud blocks come down along the curve, then everything goes up by `makeup_db`.
bool even_out(std::span<float> block, const curve::prepared_compression& c, double makeup_db) {
  const auto cut = c.reduction(level_db(block));
  const auto gain = cut ? curve::linear(-*cut) : cut;
  if (!gain)
    return false; // the block holds a sample that is infinite or not a number
  for (float& sample : block)
    sample *= float(*gain * std::pow(10, makeup_db / 20));
  return true;
}
```

<!-- output: examples/curve_voice.out -->
```text
            before    after
a pause     -120 dB  -120 dB
a whisper    -49 dB   -31 dB
talking      -27 dB   -18 dB
a shout       -4 dB   -10 dB
```

Whisper and shout were 45 dB apart, and are 21 dB apart now. `level_db` is this program's
own way to measure: the library takes any scale of decibels, as long as the threshold is
on the same one. The pause here is silent; hiss in a real one comes up by the 18 dB too.

A gain that jumps from one block to the next can be heard. To let it glide, put
[`signal-envelope`](../signal-envelope/USAGE.md) between the curve and the sound. The two
are put together, with a filter around them, in
[`audio-dynamics`](../audio-dynamics/USAGE.md).

## When it goes wrong

`curve::error` has two values that you can meet. `invalid_parameter` is a setting that
makes no curve: a ratio below 1, a negative knee or range. `invalid_input` is a level that
is infinite or not a number, or a positive number given to `linear`. (The third,
`unrepresentable`, needs a level near the largest `double`.) `describe` says them in
words:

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

The last one meets you with the first pause: the level of digital silence is minus
infinity, and that is no number to look up. Add a little before taking the logarithm, as
`level_db` in `examples/curve_voice.cpp` does with `1e-12`.

## Testing your program

A curve is a function: the same level gives the same cut, and nothing is kept between two
calls. Test your settings as the first program does, with the levels that matter to you
and the numbers you expect.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The curve is right and quick (about 2 ns a level,
[measured](README.md#benchmarks) on a 2.8 GHz Haswell processor). Around it, a program
moves between decibels and factors by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto gain = cut ? curve::linear(-*cut) : cut;` breaks 1: the curve gives a
  positive number of decibels, and its own `linear` wants a negative one. Wanted:
  `c.gain(level)`, the factor itself.
- `sample *= float(*gain * std::pow(10, makeup_db / 20));` breaks 4: a compressor that
  only turns down is half of one. Wanted: `.makeup_db = 18` in the settings.
- `return 10 * std::log10(sum / double(block.size()) + 1e-12); // -120 dB for silence`
  breaks 5: silence is refused, so each program finds a small number to add. Wanted: a cut
  of 0 at minus infinity.
- Held by the release check: `tests/test.cpp`.
