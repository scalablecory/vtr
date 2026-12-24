# fmath: math before the program starts, and where there is no math library

`std::pow` in a `constexpr` table is not C++23, and an image without an operating system
has no `std::pow` at all. These functions work in both places. The compiler can fill a
table with them, and the program that you ship holds only the numbers. They are made of
nothing but the basic operations of `double`, so with the option below two machines get
the same bits.

Some of them are not in the standard library anywhere: with the normal and the chi-squared
distribution, a program can say how often luck alone would do what it sees.

On a desktop, at run time, take `<cmath>` where it has the function: `pow` there took a
tenth of the time with GCC, and a fifth with Clang.

## A first program

<!-- example: examples/fmath_first.cpp -->
```cpp
// A lamp that fades evenly. To the eye, half as bright is about a fifth of the light, so a
// dimmer looks up how long to switch its LED on: 4096 steps for 256 positions of a knob.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/fmath/fmath.hpp>

constexpr std::array<std::uint16_t, 256> make_steps() {
  std::array<std::uint16_t, 256> steps{};
  for (unsigned knob = 0; knob < steps.size(); ++knob)
    steps[knob] = static_cast<std::uint16_t>(vtr::fmath::pow(knob / 255.0, 2.2) * 4095 + 0.5);
  return steps;
}

constexpr auto steps = make_steps(); // by the compiler: the program holds only the table

int main() {
  for (const unsigned knob : {0u, 32u, 64u, 96u, 128u, 160u, 192u, 224u, 255u})
    std::printf("knob %3u: on for %4u of 4096 |%.*s\n", knob, unsigned{steps[knob]},
                steps[knob] / 128, "################################");
}
```

<!-- output: examples/fmath_first.out -->
```text
knob   0: on for    0 of 4096 |
knob  32: on for   43 of 4096 |
knob  64: on for  196 of 4096 |#
knob  96: on for  477 of 4096 |###
knob 128: on for  899 of 4096 |#######
knob 160: on for 1469 of 4096 |###########
knob 192: on for 2193 of 4096 |#################
knob 224: on for 3079 of 4096 |########################
knob 255: on for 4095 of 4096 |###############################
```

`make_steps` is a plain function; the word `constexpr` before the table makes the compiler
run it. For a larger table you may have to raise the compiler's limit, with
`-fconstexpr-steps=` for Clang and `-fconstexpr-ops-limit=` for GCC. `sin`, `cos`,
`atan2`, `exp`, `log`, `sqrt`, `cbrt` and `hypot` work the same way, with the names and
the radians of `<cmath>`. The library is headers only: include `<vtr/fmath/fmath.hpp>` and
link `vtr::fmath`.

**Compile with `-ffp-contract=off`.** Linking the library does not set it. Without it,
some compilers join a multiplication and an addition into one step on processors that can.
The results then differ from what this guide says, and from what the same compiler
calculates in advance.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Tell luck from a loaded die

One number came up 143 times in 600 rolls instead of 100. Can that happen to a fair die?

<!-- example: examples/fmath_dice.cpp#luck -->
```cpp
// How often a fair die is at least as uneven as this one was, from 0 to 1.
double luck(const std::array<int, 6>& came_up) {
  double rolls = 0;
  for (const int times : came_up)
    rolls += times;
  const double expected = rolls / 6;
  double unevenness = 0;
  for (const int times : came_up)
    unevenness += (times - expected) * (times - expected) / expected;
  return vtr::fmath::chi2_sf(unevenness, 5); // one less than there are numbers
}
```

<!-- output: examples/fmath_dice.out -->
```text
the red die:  0.611
the blue die: 0.000134
```

The first die is nothing special: 61 of 100 fair dice are as uneven, or more so. Of the
second kind there is 1 in 7,437. Many people stop believing in luck below 0.05 or 0.01;
choose your limit before you look. Do not roll twenty dice and pick the worst: among
twenty fair ones, at least one falls below 0.05 in 64 of 100 cases. Divide the limit by
the number of dice.

The same test works for whatever happens independently and has an expected count: visitors
that were sent to one of eight servers at random, but not requests that come in bursts.
The number of servers takes the place of the 6, and one less that of the 5. **Subtract one
more for each value that you took from the same counts.** You compare goals in each match
with a Poisson distribution, whose average you got from those matches: then it is two less
than there are counts. Forget it, and what does not fit looks like luck.

Each expected count should be 5 or more, and with no rolls at all the answer is NaN. With
millions of counts even a difference that harms nobody is no luck any more.

## Say how sure you are

52 of 100 people prefer tea. Is that a majority of everybody? A share alone does not say.

<!-- example: examples/fmath_poll.cpp#poll -->
```cpp
struct range {
  double from, to;
};

// Where the share among everybody lies, in 95 of 100 such polls (Wilson's interval).
range share(double yes, double asked) {
  const double z = vtr::fmath::normal_quantile(0.975); // 2.5 of 100 on each side
  const double seen = yes / asked, more = z * z / asked;
  const double middle = seen + more / 2;
  const double half = z * vtr::fmath::sqrt((seen * (1 - seen) + more / 4) / asked);
  const double from = (middle - half) / (1 + more), to = (middle + half) / (1 + more);
  return {from < 0 ? 0 : from, to > 1 ? 1 : to}; // rounding can put them just outside
}
```

<!-- output: examples/fmath_poll.out -->
```text
  52 of  100: between 42% and 62%
 520 of 1000: between 49% and 55%
5200 of 10000: between 51% and 53%
   3 of    3: between 44% and 100%
```

Only 10,000 answers show a majority. And three of three do not make 100%, which is why
this formula is a better choice than the one that most people remember.
`normal_quantile(0.975)` is the well-known 1.96; for 99 of 100, take
`normal_quantile(0.995)`. Ask at least one person: with nobody asked, the result is NaN.

All of this holds for people picked at random from everybody. Visitors of a tea shop, or
whoever cared to answer, say nothing about the others, however many they are.

## When it goes wrong

Nothing here throws or sets `errno`. A question without an answer gives NaN: the logarithm
or the square root of a negative number, a chi-squared test with no degrees of freedom, a
`normal_quantile` outside 0 to 1. NaN is equal to nothing, itself included: every
comparison with it is false, but `!=`, which is true. Ask `vtr::fmath::isnan`. A result
that is too large is infinite. A compiler option such as `-ffast-math` assumes that there
is no NaN and breaks these answers.

`chi2_sf` takes a negative value as 0 and answers 1.

There is no `tan`, `asin` or `acos`, nothing for `float`, and no t distribution, which you
would want for the average of a few measurements.

## Testing your program

These are plain functions. A `static_assert` can hold a test, and
`make_steps()[255] == 4095` is a good one for the first program. Compare other results
with a tolerance. The functions that `<cmath>` has too are within 1 or 2 units in the last
place of a `double`, of which a number has nearly sixteen digits. These are not:

| Function | Off by at most, in units in the last place |
|---|---|
| `pow`, result from 0.000001 to 1,000,000 | 1.5 |
| `pow`, result from 1e-43 to 1e43 | 5 |
| `pow`, any other result | 33 |
| `normal_cdf`, from -5 to 5 | 64 |
| `normal_cdf`, down to -37 | 1,051 |

Those are the worst of 300,000 random arguments each. Even the last row leaves twelve
correct digits, `chi2_sf` has at least eleven, and `lgamma` has fourteen.
[The README](README.md) has the bound for each function and says what it was compared
with.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The accuracy of each function is known and tested. The statistics are there as
formulas and not yet as answers.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return vtr::fmath::chi2_sf(unevenness, 5); // one less than there are numbers` breaks
  2: a wrong count of degrees gives a believable wrong answer. Wanted:
  `chi2_test(came_up)`.
- `const double half = z * vtr::fmath::sqrt((seen * (1 - seen) + more / 4) / asked);`
  breaks 1: a formula from a book in the middle of a poll. Wanted:
  `share_interval(52, 100)`.
- "Compile code that includes `fmath` with" breaks 2: a compiler option that nobody checks
  decides over the last digits. Wanted: `vtr::fmath` brings the option along.
- "Single precision, `tan`, `asin`, `acos`, the gamma function of negative" breaks 4: a
  chip that calculates in `float` has nothing here. Wanted: the same functions for
  `float`.
