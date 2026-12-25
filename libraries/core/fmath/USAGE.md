# fmath: math before the program starts, and where there is no math library

`std::pow` in a `constexpr` table is not C++23, and an image without an operating system
has no `std::pow` at all. These functions work in both places. The compiler can fill a
table with them, and the program that you ship holds only the numbers. For chips that
calculate in `float`, there is a second set that never touches a `double`.

Some answers are not in the standard library anywhere: whether an uneven count was luck,
and how sure you can be of a share that you measured.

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
`-fconstexpr-steps=` for Clang and `-fconstexpr-ops-limit=` for GCC. `sin`, `cos`, `tan`,
`asin`, `acos`, `atan`, `atan2`, `exp`, `log`, `sqrt`, `cbrt` and `hypot` work the same
way, with the names and the radians of `<cmath>`. The library is headers only: include
`<vtr/fmath/fmath.hpp>` and link `vtr::fmath`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Calculate in float

Many small chips have hardware for `float` and none for `double`, so one `double` drags a
library of slow substitutes into the program. `<vtr/fmath/single.hpp>` has C's functions
for `float`, under C's names:

<!-- example: examples/fmath_tilt.cpp#tilt -->
```cpp
struct tilt {
  float forward, sideways; // degrees
};

constexpr tilt tilt_of(float x, float y, float z) { // from the sensor, in any unit
  constexpr float degrees = 57.29578f;              // in a radian
  return {vtr::fmath::atan2f(x, vtr::fmath::hypotf(y, z)) * degrees,
          vtr::fmath::atan2f(y, z) * degrees};
}
```

<!-- output: examples/fmath_tilt.out -->
```text
a flat table:    0.0 forward,   0.0 sideways
a shelf:        -1.2 forward,   2.0 sideways
on its edge:     0.0 forward,  90.0 sideways
```

There are `sqrtf`, `cbrtf`, `hypotf`, `expf`, `expm1f`, `logf`, `log1pf`, `powf`, `sinf`,
`cosf`, `tanf`, `asinf`, `acosf`, `atanf` and `atan2f`. They calculate with whole numbers
and round once, at the end. So a table from the compiler, your desktop and the chip agree
in every bit; only `-ffast-math` spoils that. The statistics below calculate in `double`.

## Tell luck from a loaded die

One number came up 143 times in 600 rolls instead of 100. Can that happen to a fair die?
This is in `<vtr/fmath/statistics.hpp>`:

<!-- example: examples/fmath_dice.cpp#luck -->
```cpp
const int red[] = {93, 109, 98, 104, 88, 108}; // how often each number came up
const int blue[] = {79, 92, 101, 97, 88, 143};

if (const auto fair = vtr::fmath::chi2_test(red))
  std::printf("the red die:  luck does this in %.4f of all cases\n", fair->p_value);
if (const auto fair = vtr::fmath::chi2_test(blue))
  std::printf("the blue die: luck does this in %.4f of all cases\n", fair->p_value);
```

The first die is nothing special: 61 of 100 fair dice are as uneven, or more so. Of the
second kind there is 1 in 7,437. Many people stop believing in luck below 0.05 or 0.01;
choose your limit before you look. Do not roll twenty dice and pick the worst: among
twenty fair ones, at least one falls below 0.05 in 64 of 100 cases. Divide the limit by
the number of dice.

If not everything is equally likely, say in what proportion you expect it:

<!-- example: examples/fmath_dice.cpp#peas -->
```cpp
const int peas[] = {315, 101, 108, 32}; // round or wrinkled, yellow or green
if (const auto mendel = vtr::fmath::chi2_test(peas, {9, 3, 3, 1}))
  std::printf("Mendel's 9:3:3:1: luck misses it by as much in %.2f of all cases\n",
              mendel->p_value);
```

<!-- output: examples/fmath_dice.out -->
```text
the red die:  luck does this in 0.6113 of all cases
the blue die: luck does this in 0.0001 of all cases
Mendel's 9:3:3:1: luck misses it by as much in 0.93 of all cases
```

`chi2_test` is the chi-squared test. It takes an array, a `std::array`, a `std::vector` or
a `std::span`, for whatever happens independently: visitors that were sent to one of eight
servers at random, but not requests that come in bursts. The proportions can be in any
unit.

What you expect can also come from a formula. The Prussian army counted soldiers killed by
the kick of a horse. Did each accident happen by itself, or did one bring the next?

<!-- example: examples/fmath_kicks.cpp#kicks -->
```cpp
// How many of the 200 yearly reports named no death, one, and two or more.
const int reports[] = {109, 65, 26};
const double average = 122.0 / 200; // deaths in a report

// Poisson's distribution: how often accidents that do not depend on each other come together.
const double none = vtr::fmath::exp(-average);
const double one = none * average;
const double alone[] = {none, one, 1 - none - one}; // the last: two or more

if (const auto chance = vtr::fmath::chi2_test(reports, alone, {.fitted = 1}))
  std::printf("luck alone differs as much in %.2f of all cases\n", chance->p_value);
```

<!-- output: examples/fmath_kicks.out -->
```text
luck alone differs as much in 0.80 of all cases
```

Each by itself will do: nothing here asks for another reason. Three things to watch, since
the function cannot see them:

- **Does the list have every case?** Proportions are brought to the counts' total, so a
  formula for "exactly two" in the place of "two or more" gives a wrong answer without a
  word.
- **Did you take a value from the same counts?** The average came from these reports, so
  they agree with it a little better than they should. `.fitted = 1` says so. Forget it,
  and what does not fit looks like luck.
- **Are there enough?** `fair->least_expected` is the smallest count that was expected.
  Below 5 the answer is only roughly right: count longer, or add the rarest cases
  together. With millions of counts even a difference that harms nobody is no luck any
  more.

## Say how sure you are

52 of 100 people prefer tea. Is that a majority of everybody? A share alone does not say.

<!-- example: examples/fmath_poll.cpp#poll -->
```cpp
void show(int yes, int asked) {
  if (const auto share = vtr::fmath::share_interval(yes, asked))
    std::printf("%5d of %5d: between %2.0f%% and %2.0f%%\n", yes, asked, 100 * share->from,
                100 * share->to);
}
```

The next question comes at once: is it different in another town? The output below has
both, and more people for each.

<!-- example: examples/fmath_poll.cpp#towns -->
```cpp
// 52 of 100 people here, 61 of 100 there; then ten times as many.
if (const auto towns = vtr::fmath::compare_shares(52, 100, 61, 100))
  std::printf("luck alone puts two towns so far apart in %.2f of all cases\n", towns->p_value);
if (const auto towns = vtr::fmath::compare_shares(520, 1000, 610, 1000))
  std::printf("with ten times as many people, in %.5f\n", towns->p_value);
```

<!-- output: examples/fmath_poll.out -->
```text
   52 of   100: between 42% and 62%
  520 of  1000: between 49% and 55%
 5200 of 10000: between 51% and 53%
    3 of     3: between 44% and 100%
luck alone puts two towns so far apart in 0.20 of all cases
with ten times as many people, in 0.00005
```

Only 10,000 answers show a majority. And three of three do not make 100%, which is why
this formula, Wilson's, is a better choice than the one that most people remember. On
average it is right for 95 of 100 such polls, though for less when nearly everybody, or
nearly nobody, says yes. `share_interval(yes, asked, 0.99)` is more careful, and wider.

Two towns are not different because one has the larger share: 52 and 61 of 100 mean
little. Ask `compare_shares`, not whether the two ranges overlap, which misses real
differences. It is for two groups of different people, as when each visitor sees one of
two pages. Like `chi2_test` it needs enough of them: with 3 of 3 against 0 of 3,
`least_expected` is 1.5, and the answer of 0.01 should be 0.1.

All of this holds for people picked at random from everybody. Visitors of a tea shop, or
whoever cared to answer, say nothing about the others, however many they are.

## When it goes wrong

Nothing here throws or sets `errno`.

- **`chi2_test`, `share_interval` and `compare_shares` give an empty `std::optional`** for
  a question without an answer: counts that are all 0, or negative; only one count;
  something expected that is not above 0; nobody asked, or more people who said yes than
  were asked; two groups that all said yes; a confidence that is not between 0 and 1, such
  as 95 for 0.95. Use the `if` of the examples: `->` on an empty one reads a number that
  means nothing, often 0. Counts and proportions of different lengths are a mistake in the
  program, which ends with a message.
- **The functions of `<cmath>` give NaN** there, as they do in C: the logarithm or the
  square root of a negative number, the arc sine of 2. NaN is equal to nothing, itself
  included: every comparison with it is false, but `!=`, which is true. Ask
  `vtr::fmath::isnan`. A result that is too large is infinite.
- **`-ffast-math` breaks everything here,** the functions for `float` included: the
  compiler then assumes that there is no NaN, and the smallest numbers become 0. You can
  get a wrong number that looks right.
- **The last digit of a `double` can depend on the compiler's options.** Some compilers
  join a multiplication and an addition into one step, on processors that can or when they
  calculate a result in advance, and then two calls with the same numbers may differ. All
  results stay as accurate as said below. If two machines have to agree in every bit,
  compile with `-ffp-contract=off`. The functions for `float` do not need it.

## Testing your program

These are plain functions. A `static_assert` can hold a test, and
`make_steps()[255] == 4095` is a good one for the first program. Compare other results
with a tolerance. The functions that `<cmath>` has too are within 1 or 2 units in the last
place of a `double`, of which a number has nearly sixteen digits, and those for `float`
within 1 unit of theirs. These are not:

| Function | Off by at most, in units in the last place |
|---|---|
| `pow`, result from 0.000001 to 1,000,000 | 1.5 |
| `pow`, result from 1e-43 to 1e43 | 5 |
| `pow`, any other result | 33 |
| `normal_cdf`, from -5 to 5 | 64 |
| `normal_cdf`, down to -37 | 1,051 |

Those are the worst of 300,000 random arguments each. Even the last row leaves twelve
correct digits, the probability of `chi2_test` has at least eleven, and `lgamma` has
fourteen. [The README](README.md) has the bound for each function and says what it was
compared with.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The accuracy of each function is known and tested; those for `float` with one argument at
every `float` there is. Below the answers are the distributions that they are made of, for
a test that is not here: `normal_cdf`, `normal_quantile`, `chi2_sf`, `chi2_quantile`,
`gamma_p`. Not there: the t distribution, which you would want for the average of a few
measurements, and the gamma function of negative numbers.
