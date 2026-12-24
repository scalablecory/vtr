# charconv: a text that is a number, and nothing but a number

`std::stoi("80x")` is 80. `std::from_chars` says so too, reports success, and leaves it to
you to see that something was left over. `std::stod("3,20")` is 3 in one
locale and 3.2 in another. These functions take a text as a number only when all of it is
one, say what was wrong otherwise, and know no locale.

They need no operating system and no heap, which is what they were written for: in a
program without an operating system `<charconv>` does not even compile, not for whole
numbers either.

On Linux the standard library's are faster: hardly for `12.50`, over ten times for
seventeen digits, and hundreds of times for very large and very small numbers. Where speed
matters, take those and check that they read all of the text. For reading alone there is
also fast_float, headers with no heap; it writes no numbers.

## A first program

<!-- example: examples/charconv_first.cpp -->
```cpp
// Adds up what people typed into a form, and says what was wrong with the rest.
#include <cstdio>
#include <string_view>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

int main() {
  double sum = 0;
  for (const std::string_view typed : {"12.50", "7", ".25", "3,20", "12x", "", "1e999"}) {
    const auto amount = cc::to_double(typed);
    if (amount)
      sum += *amount;
    else
      std::printf("\"%.*s\": %s\n", static_cast<int>(typed.size()), typed.data(),
                  cc::describe(amount.error()));
  }
  char text[cc::max_fixed_chars(2)];
  const std::size_t length = cc::format_fixed(sum, 2, text);
  std::printf("sum: %.*s\n", static_cast<int>(length), text);
}
```

<!-- output: examples/charconv_first.out -->
```text
"3,20": invalid number
"12x": invalid number
"": invalid number
"1e999": number out of range
sum: 19.75
```

`to_double` returns a `std::expected`: the number, or why there is none. `describe` has a
text for each of the two reasons. It takes `-3.5`, `.25`, `5.` and `1.5e-3`, with a point
and never a comma. `format_fixed` writes as many digits after the point as you say, into
an array of yours, and returns how many characters it wrote; it adds no zero byte at the
end. An array of `max_fixed_chars(2)` characters has room for every `double`; when a
smaller one is too small, the result is 0. Link `vtr::charconv`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take a port from a settings file

The type that you ask for is the range that you accept: a port is a `std::uint16_t`, so
70000 and -1 are refused without a comparison of your own. In a type without negative
numbers a `-` is no part of a number.

<!-- example: examples/charconv_settings.cpp#port -->
```cpp
// The port that the text names, or 0 after saying what is wrong with it.
std::uint16_t port_from(std::string_view text) {
  const auto port = cc::to_integer<std::uint16_t>(text);
  if (port && *port != 0)
    return *port;
  std::printf("port \"%.*s\": %s\n", static_cast<int>(text.size()), text.data(),
              port ? "0 is no port" : cc::describe(port.error()));
  return 0;
}
```

This function got `8080`, `08080`, `80x`, `80` with a space before it, `-1`, `70000` and
`0`. The last line is of the clock below:

<!-- output: examples/charconv_settings.out -->
```text
listening on 8080
listening on 8080
port "80x": invalid number
port " 80": invalid number
port "-1": invalid number
port "70000": number out of range
port "0": 0 is no port
07:05:09
```

`to_integer` is in `<vtr/charconv/integer.hpp>`, for every whole number type of up to 64
bits. It takes digits, and a `-` for a type that has negative numbers. Zeros in front are
allowed, a `+` or a space is not. A constant can be read while the program is compiled, so
a `static_assert` can hold a test. A program that uses only this header has no
floating-point code in it.

## Write a clock

The last argument of `format_integer` is the least number of digits; it fills up with
zeros:

<!-- example: examples/charconv_settings.cpp#clock -->
```cpp
void print_time_of_day(unsigned seconds) {
  char text[8] = {'0', '0', ':', '0', '0', ':', '0', '0'};
  const std::span<char> out = text;
  cc::format_integer(seconds / 3600 % 24, out.subspan(0, 2), 2);
  cc::format_integer(seconds / 60 % 60, out.subspan(3, 2), 2);
  cc::format_integer(seconds % 60, out.subspan(6, 2), 2);
  std::printf("%.8s\n", text);
}
```

It returns 0 and writes nothing when the number does not fit. Here `% 24` and `% 60` see
to it that each does; otherwise check the length.

## Get the same number back

A file or a message must often give back exactly the number that went in. Fifteen digits
are sometimes too few, and seventeen look bad:

<!-- output: examples/charconv_same_number.out -->
```text
15 digits 0.1                    the same
17 digits 0.10000000000000001    the same
shortest  0.1                    the same
15 digits 0.3                    ANOTHER NUMBER
17 digits 0.30000000000000004    the same
shortest  0.30000000000000004    the same
```

`format_double` writes the fewest digits that are still the same `double`:

<!-- example: examples/charconv_same_number.cpp#shortest -->
```cpp
char text[cc::max_double_chars];
const std::string_view shortest(text, cc::format_double(value, text));
```

It writes the way `std::to_chars` does, with an exponent wherever that is shorter: 100000
comes out as `1e+05`. That is right for JSON; for people use `format_fixed`. It is in the
same header, and `max_double_chars`, 24, is always enough. A `float` is
made a `double` first, and then 0.1 comes out as `0.10000000149011612`.

## When it goes wrong

`to_integer` and `to_double` give one of two errors and never throw:

| `amount.error()` | What the text was |
|---|---|
| `cc::error::invalid` | no number, or more than a number: empty, a space, `3,20`, `+1`, `0x10`, `nan`, and `1` with the line end that `fgets` leaves |
| `cc::error::out_of_range` | a number, but outside the type: 300 or -200 for 8 bits |

A number too close to zero for a `double`, such as `1e-400`, is no error: it becomes 0.

**Text from strangers:** limit how long a number may be, and how many of them you take. 32
characters are enough for every `double` in its shortest form, and a text with hundreds of
digits can take 34 µs. But short ones are costly too: `1e-300` took 1.9 µs to read, where
`12.50` took 0.01, and 16 µs to write (a Ryzen 9 5950X with other work on it; [more
numbers](README.md#known-hazards)). A megabyte of such numbers, read and written again,
keeps a processor busy for more than two seconds.

All of `to_double` uses up to 1.4 KB of stack, and `format_double` 3 KB, which counts on a
microcontroller.

`format_double` of a NaN or an infinity ends the program, because its text could not be
read back. `format_fixed` writes them as `nan` and `inf`.

`format_fixed` rounds the number that the `double` really is. 1.005 is a little less than
that, so with two digits it is `1.00`, as `printf` has it too. A number exactly in the
middle goes to the even digit: 0.125 is `0.12`, and 0.375 is `0.38`. The first program may
add up a form; books that must agree to the cent count in whole cents.

## Testing your program

Nothing has to be replaced: these are plain functions of their arguments. The answers are
the same without an operating system. A test compares some 470 of them, on each kind of
board that vtr boots on, with exact arithmetic:

<!-- expected: ../../../CMakeLists.txt#charconv_values_qemu -->
```text
charconv values ok
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The conversions are complete and tested against exact arithmetic, and vtr's own web server
uses them. Writing a number takes more lines than it should.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `char text[cc::max_fixed_chars(2)];` breaks 1: an array, a length and a cast stand
  between a number and its text. Wanted: `std::puts(cc::fixed(sum, 2).c_str());`, an
  object that holds its characters.
- `cc::format_integer(seconds % 60, out.subspan(6, 2), 2);` breaks 2: a number that does
  not fit gives 0, and nothing says so when nobody looks. Wanted: a result that the
  compiler does not let you drop.
- "a `float` converts through `double`" breaks 4: the text of a `float` is longer than it
  has to be. Wanted: `cc::format_float(0.1f, text)`, which gives `0.1`.
- "a hundred times slower than the usual ones" breaks 4: with long numbers from strangers,
  your program needs a limit of its own. Wanted: a time that hardly depends on the number.
