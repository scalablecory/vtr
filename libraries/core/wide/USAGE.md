# wide: whole numbers of 128 bits, 256 bits and more

`ticks * 1'000'000'000 / ticks_per_second` is right in every test and wrong in the field:
the product passes 64 bits, and nobody notices until the machine has run for six seconds.
This library has whole numbers that are wide enough. They look like the built-in ones, on
a desktop and on a microcontroller, and work while the program is compiled too.

For 128 bits on a 64-bit processor GCC and Clang have `unsigned __int128`, which is
faster, and `__builtin_mul_overflow` tells you when a product does not fit. For more bits
Clang has `_BitInt(256)`; GCC 14 has it in C only. Take this library when you want one
type of 128 or 256 bits that every compiler and every processor knows. For thousands of
digits, or a length that is known only when the program runs, take GMP. Do not build
cryptography from it: how long a division takes depends on the numbers, and that gives
secrets away.

## A first program

<!-- example: examples/wide_first.cpp -->
```cpp
// How long has this machine been running? A processor's counter says 3,417,600,000 for each
// second; people want nanoseconds.
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/wide/wide.hpp>

using vtr::wide::uint128;

constexpr std::uint64_t ticks_per_second = 3'417'600'000;

std::uint64_t in_64_bits(std::uint64_t ticks) { return ticks * 1'000'000'000 / ticks_per_second; }

std::uint64_t nanoseconds(std::uint64_t ticks) {
  return (uint128(ticks) * 1'000'000'000u / ticks_per_second).low64();
}

int main() {
  std::puts("after      in 64 bits            with uint128");
  for (const auto& [name, seconds] :
       {std::pair("5 seconds", 5), {"6 seconds", 6}, {"a day", 86400}, {"a year", 31536000}}) {
    const std::uint64_t ticks = static_cast<std::uint64_t>(seconds) * ticks_per_second;
    std::printf("%-10s %-21llu %llu\n", name, static_cast<unsigned long long>(in_64_bits(ticks)),
                static_cast<unsigned long long>(nanoseconds(ticks)));
  }
}
```

<!-- output: examples/wide_first.out -->
```text
after      in 64 bits            with uint128
5 seconds  5000000000            5000000000
6 seconds  602427412             6000000000
a day      1055598118            86400000000000
a year     2065659719            31536000000000000
```

Make one operand a `uint128` and the rest follows. `low64()` takes the lowest 64 bits, as
a `std::uint64_t`, or a `std::int64_t` from an `int128`. Here that is all there is: 64
bits of nanoseconds last for 584 years. Next to an unsigned type a plain number needs its
`u`, or the line does not compile; `int128` takes either. The library is one header; link
`vtr::wide`.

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
`UInt<512>`, in steps of 64, and all of them have the same functions. `square` returns a
number of twice the width, so nothing in `spread` can overflow, whatever 64-bit values
come in. `to_double()` rounds only once, at the end, when the large parts have canceled.
`isqrt` is there too, the whole part of a square root. Without any value at all there is
no average, and the division ends the program.

`spread` divides by the number of values. That is right when they are all that you ask
about, as these clocks are. When they are a sample, and you want the spread of the many
that you did not measure, divide by one less: `sqrt(difference / (count * (count - 1)))`.

With `double` you would subtract the first value from each before you sum. That works as
long as they lie close together. A square and its sum took 5 ns on a 2.8 GHz Haswell, and
a division 86 ([the numbers](README.md#benchmarks)): add for each value, divide at the
end.

## Notice that a result does not fit

In how many orders can a pack of cards lie? `print` writes one of these numbers in
decimal:

<!-- example: examples/wide_limit.cpp#print -->
```cpp
void print(unsigned n, const uint256& value) {
  char digits[78]; // as many as the largest 256-bit number has
  const char* end = to_chars(digits, digits + sizeof digits, value);
  std::printf("%u! = %.*s\n", n, static_cast<int>(end - digits), digits);
}
```

`+`, `-` and `*` drop what does not fit, as they do for `unsigned`. `mul_overflow` returns
true when that happens, and puts the rest that does fit into its last argument.
`add_overflow` and `sub_overflow` are called the same way:

<!-- example: examples/wide_limit.cpp#overflow -->
```cpp
uint256 orders = 1u;
for (unsigned n = 2;; ++n) {
  uint256 next;
  if (mul_overflow(orders, uint256(n), next)) {
    std::printf("%u! does not fit in 256 bits\n", n);
    break;
  }
  orders = next;
  if (n == 52)
    print(n, orders);
}
```

<!-- output: examples/wide_limit.out -->
```text
52! = 80658175170943878571660636856403766975289505440883277824000000000000
58! does not fit in 256 bits
```

Another way to be safe is `mul_full(a, b)`, whose result has the bits of both.

## When it goes wrong

- **A result that is too large** is cut off, and nothing says so, unless you ask as above.
  `low64()` cuts too. A shift by the full width or more gives 0, or -1 for a negative
  number to the right.
- **`/` drops the rest**, as it does for `int`. 5 % of 1,999 cents is 99 that way, not
  100. For money add half of the divisor first: `(cents * 5 + 50) / 100`, and take it away
  instead when the amount is negative.
- **A `double` does not compile** where a wide number is expected. Convert it to a
  built-in type yourself, after you have checked that it fits there.
- **A division by zero** ends the program with `vtr panic: wide: division by zero`; in a
  constant it does not compile.
- **`to_chars` returns `nullptr`** when the array is too short. `Bits / 3 + 2` characters
  are always enough, the sign included. It writes no zero byte at the end.
- **`from_decimal("12,5")` is 125.** It reads constants of your own: it skips whatever is
  no digit, and drops what does not fit. Check a text from a file before you give it one.

## Testing your program

These are plain values, with nothing to replace, and a `static_assert` can hold a test.
The library's own tests compare it with the compiler's `__int128`, and wider results with
division by hand. On a 32-bit processor it calculates in smaller pieces, with the same
results; to run that code on a desktop, compile all of your program with
`-DVTR_WIDE_LIMB_BITS=32`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is complete and exact, and vtr's clock measurements rest on it. Getting
numbers in and out is not up to the rest.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const char* end = to_chars(digits, digits + sizeof digits, value);` breaks 1: each
  program that prints one writes such a function first. Wanted:
  `std::format("{}", value)`, or a call that returns the text.
- "skips non-digit characters" breaks 2: no function tells a number from a typing error.
  Wanted: `from_text<uint256>(text)`, which refuses as `charconv`'s `to_integer` does.
- `return (uint128(ticks) * 1'000'000'000u / ticks_per_second).low64();` breaks 2: a
  result that does not fit is cut without a word. Wanted: `to<std::uint64_t>(value)`,
  which gives nothing then.
