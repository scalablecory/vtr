# wide: whole numbers of 128 bits, 256 bits and more

`ticks * 1'000'000'000 / ticks_per_second` is right in every test and wrong in the field:
the product passes 64 bits, and nobody notices until the clock has run for seven days.
This library has whole numbers that are wide enough. They look like the built-in ones, on
a desktop and on a microcontroller, and work while the program is compiled too.

For 128 bits on a 64-bit processor GCC and Clang have `unsigned __int128`, which is
faster, and `__builtin_mul_overflow` tells you when a product does not fit. For more bits
Clang has `_BitInt(256)`; GCC 14 has it in C only. Take this library when you want one
type of 128 or 256 bits for GCC and Clang, on processors of 32 and of 64 bits. For
thousands of digits, or a length that is known only when the program runs, take GMP. Do
not build cryptography from it: how long a division takes depends on the numbers, and that
gives secrets away.

## A first program

<!-- example: examples/wide_first.cpp -->
```cpp
// How long has this clock been running? Its crystal swings 32,768 times in each second, and
// a counter counts that; people want nanoseconds.
#include <cstdint>
#include <cstdio>
#include <optional>
#include <utility>
#include <vtr/wide/wide.hpp>

namespace wide = vtr::wide;

constexpr std::uint64_t ticks_per_second = 32768;

std::uint64_t in_64_bits(std::uint64_t ticks) { return ticks * 1'000'000'000 / ticks_per_second; }

std::optional<std::uint64_t> nanoseconds(std::uint64_t ticks) {
  return wide::to<std::uint64_t>(wide::uint128(ticks) * 1'000'000'000 / ticks_per_second);
}

int main() {
  std::puts("after      in 64 bits            with uint128");
  for (const auto& [name, days] :
       {std::pair("6 days", 6), {"7 days", 7}, {"a year", 365}, {"600 years", 219145}}) {
    const std::uint64_t ticks = static_cast<std::uint64_t>(days) * 86400 * ticks_per_second;
    std::printf("%-10s %-21llu ", name, static_cast<unsigned long long>(in_64_bits(ticks)));
    if (const auto exact = nanoseconds(ticks))
      std::printf("%llu\n", static_cast<unsigned long long>(*exact));
    else
      std::puts("does not fit");
  }
}
```

<!-- output: examples/wide_first.out -->
```text
after      in 64 bits            with uint128
6 days     518400000000000       518400000000000
7 days     41850046578688        604800000000000
a year     10802608406528        31536000000000000
600 years  432216581013504       does not fit
```

Make the first operand a `uint128` and the rest follows; in `a * b / uint128(c)` the
product is cut off before. `to<std::uint64_t>` gives a number of the type that you name,
or an empty `std::optional` when it does not fit: 64 bits of nanoseconds last for 584
years. It can name any whole number of the language but `bool`, and the wide ones. The
library is one header; link `vtr::wide`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Add up squares without losing the small part

Do 86,400 clocks agree? They differ by 4 ns, and each shows a number of nineteen digits. A
`double` has room for sixteen, so the formula from the textbook gives nonsense:

<!-- output: examples/wide_spread.out -->
```text
exact:  average 1767225600000000000, spread 2.000 ns
double: average 1767225600000377600, spread squared 4362876334361193471803392
```

Exact sums give the right answer from the same formula:

<!-- example: examples/wide_spread.cpp#spread -->
```cpp
class spread {
public:
  void add(std::int64_t value) {
    sum_ += value;
    squares_ += square(int128(value));
    ++count_;
  }
  std::int64_t average() const { return (sum_ / count_).low64(); }
  // The standard deviation: sqrt(count * squares - sum * sum) / count.
  double deviation() const {
    const uint256 difference = squares_ * count_ - square(sum_); // exact, and never negative
    return std::sqrt(difference.to_double()) / static_cast<double>(count_);
  }

private:
  int128 sum_;
  uint256 squares_;
  std::uint64_t count_ = 0;
};
```

`int128`, `int256` and `uint256` are in `vtr::wide`; other widths are `Int<192>` and
`UInt<512>`, in steps of 64. `square`, of an `Int`, is a `UInt` of twice the width, so
nothing in `spread` can overflow, whatever 64-bit values come in. The average lies between
the values, so `low64()`, the lowest 64 bits, is all of it. `to_double()` rounds only
once, at the end, when the large parts have canceled. For whole numbers there is `isqrt`,
the square root of a `UInt` without what comes after the point. Add a value before you ask
for `average()`: without any, it divides by zero, and that ends the program.

`spread` divides by the number of values. That is right when they are all that you ask
about, as these clocks are. When they are a sample, and you want the spread of the many
that you did not measure, multiply its result by `sqrt(count / (count - 1.0))`.

With `double` you would subtract the first value from each before you sum. That works as
long as they lie close together. A square and its sum took 5 ns on a 2.8 GHz Haswell, and
a division 86 ([the numbers](README.md#benchmarks)): add for each value, divide at the
end.

## Print one, and notice that a result does not fit

In how many orders can a pack of cards lie? `+`, `-` and `*` drop what does not fit, as
they do for `unsigned`. `mul_overflow` puts the product into its last argument, and
returns true when that is too narrow for it. `add_overflow` and `sub_overflow` are called
the same way:

<!-- example: examples/wide_limit.cpp#overflow -->
```cpp
uint256 orders = 1;
for (unsigned n = 2;; ++n) {
  uint256 next;
  if (mul_overflow(orders, n, next)) {
    std::printf("%u! does not fit in 256 bits\n", n);
    break;
  }
  orders = next;
  if (n == 52)
    std::printf("52! = %s\n", vtr::wide::text(orders).c_str());
}
```

<!-- output: examples/wide_limit.out -->
```text
52! = 80658175170943878571660636856403766975289505440883277824000000000000
58! does not fit in 256 bits
```

Another way to be safe is `mul_full(a, b)`, for two wide numbers. Its result is as wide as
both together, 512 bits for two `uint256`, and always fits.

`text` is in `<vtr/wide/text.hpp>`, with `from_text<uint256>`, which reads a number that
somebody typed and refuses `12,5`. Link `vtr::wide-text` for them.
[Its guide](../wide-text/USAGE.md) reads a bank account's number so.

## When it goes wrong

- **A result that is too large** is cut off, and nothing says so, unless you ask as above.
  `low64()` cuts too, `to` does not. A shift by the full width or more gives 0, or -1 for
  a negative number to the right.
- **`/` drops the rest**, as it does for `int`. 5 % of 1,999 cents is 99 that way, not
  100. For money add half of the divisor first: `(cents * 5 + 50) / 100`, and take it away
  instead when the amount is negative.
- **Numbers of two widths, or an `Int` and a `UInt`, do not mix.** For a `uint128` x,
  `uint256(x) + y` works. Every other way there is `to`, which says whether the number
  fits: `to<uint128>(y)`, or `to<int256>(x)`.
- **A signed variable does not compile next to a `UInt`,** since it may be negative: the
  `i` of `for (int i = 1; ...)` in `product * i`. Write `unsigned i`, or take an `int128`
  for the product. The constant -1 does not compile there, either.
- **A `double` does not compile** where a wide number is expected. Convert it to a
  built-in type yourself, after you have checked that it fits there.
- **A division by zero** ends the program with `vtr panic: wide: division by zero`; in a
  constant it does not compile.
- **`uint128::from_decimal("12,5")` is 125.** It reads constants of your own, with
  separators where you like: it skips whatever is no digit, and drops what does not fit.
  For everybody else's texts there is `from_text`.
- **`to_chars(first, last, x)`** writes into an array of yours, without `charconv`. It
  returns where the digits end, and writes no zero byte there; or `nullptr`, when the
  array is too short. `Bits / 3 + 2` characters are always enough, the sign included.

## Testing your program

These are plain values, with nothing to replace, and a `static_assert` can hold a test.
The library's own tests compare it with the compiler's `__int128`, and wider results with
division by hand. On a 32-bit processor it calculates in smaller pieces, with the same
results; to run that code on a desktop, compile all of your program with
`-DVTR_WIDE_LIMB_BITS=32`.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is complete and exact, and vtr's clock measurements rest on it. Not there:
literals of more than 64 bits, and powers.
