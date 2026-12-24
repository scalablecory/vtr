# wide: whole numbers of 128 bits, 256 bits and more

`ticks * 1'000'000'000 / ticks_per_second` is right in every test and wrong in the field:
the product passes 64 bits, and nobody notices until the machine has run for six seconds.
This library has whole numbers that are wide enough. They look like the built-in ones, on
a desktop and on a microcontroller, and work while the program is compiled too.

For 128 bits on a 64-bit processor GCC and Clang have `unsigned __int128`, which is faster.
Take this library for more bits, for processors where that type does not exist, and where
the program has to know that a result did not fit. For thousands of digits, or a length
that is known only when the program runs, take GMP.

## A first program

<!-- example: examples/wide_first.cpp -->
```cpp
```

<!-- output: examples/wide_first.out -->
```text
```

Make one operand a `uint128` and the rest follows. `low64()` takes the lowest 64 bits, and
here that is all there is: 64 bits of nanoseconds last for 584 years. Next to an unsigned
type a plain number needs its `u`; `int128` takes either. The library is one header; link
`vtr::wide`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Add up squares without losing the small part

Do 86,400 clocks agree? They differ by 4 ns, and each shows a number of nineteen digits. A
`double` has room for sixteen, so the formula from the textbook gives nonsense:

<!-- output: examples/wide_spread.out -->
```text
```

Exact sums give the right answer from the same formula:

<!-- example: examples/wide_spread.cpp#spread -->
```cpp
```

`int128`, `int256` and `uint256` are in `vtr::wide`; other widths are `Int<192>` and
`UInt<512>`, in steps of 64. `square` returns a number of twice the width, and `isqrt` is
the whole part of the square root, so nothing in here can overflow, whatever 64-bit values
come in. Without any value at all there is no average, and the division ends the program.

With `double` you would subtract the first value from each before you sum. That works as
long as they lie close together. A square and its sum took 5 ns on a 2.8 GHz Haswell, and
a division 86 ([the numbers](README.md#benchmarks)): add for each value, divide at the end.

## Notice that a result does not fit

In how many orders can a pack of cards lie? `print` writes one of these numbers in
decimal:

<!-- example: examples/wide_limit.cpp#print -->
```cpp
```

`+`, `-` and `*` drop what does not fit, as they do for `unsigned`. `mul_overflow` says so,
and there are `add_overflow` and `sub_overflow`:

<!-- example: examples/wide_limit.cpp#overflow -->
```cpp
```

<!-- output: examples/wide_limit.out -->
```text
```

Another way to be safe is `mul_full(a, b)`, whose result has the bits of both.

## When it goes wrong

- **A result that is too large** is cut off, and nothing says so, unless you ask as above.
  `low64()` cuts too.
- **A division by zero** ends the program with `vtr panic: wide: division by zero`; in a
  constant it does not compile.
- **`to_chars` returns `nullptr`** when the array is too short. A third as many characters as
  the number has bits is always enough, and one more for the sign. It writes no zero byte at
  the end.
- **`from_decimal("12,5")` is 125.** It reads constants of your own: it skips whatever is no
  digit, and drops what does not fit. Check a text from a file before you give it one.

## Testing your program

These are plain values, with nothing to replace, and a `static_assert` can hold a test.
The library's own tests compare it with the compiler's `__int128`, and wider results with
division by hand, in both of its forms: the one that calculates in pieces of 64 bits and
the one for processors that cannot multiply those. To test your program on a desktop as it
will be there, compile all of it with `-DVTR_WIDE_LIMB_BITS=32`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The arithmetic is complete and exact, and vtr's clock measurements rest on it. Getting
numbers in and out is not up to the rest.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const char* end = to_chars(digits, digits + sizeof digits, value);` breaks 1: each
  program that prints one writes such a function first. Wanted: `std::format("{}", value)`,
  or a call that returns the text.
- "skips non-digit characters" breaks 2: no function tells a number from a typing error.
  Wanted: `from_text<uint256>(text)`, which refuses as `charconv`'s `to_integer` does.
- `return (uint128(ticks) * 1'000'000'000u / ticks_per_second).low64();` breaks 2: a
  result that does not fit is cut without a word. Wanted: `to<std::uint64_t>(value)`, which
  gives nothing then.
