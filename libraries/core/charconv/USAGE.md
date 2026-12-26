# charconv: a text that is a number, and nothing but a number

`std::stoi("80x")` is 80. `std::from_chars` says so too, reports success, and leaves it to
you to see that something was left over. `std::stod("3,20")` is 3 in one
locale and 3.2 in another. These functions take a text as a number only when all of it is
one, say what was wrong otherwise, and know no locale. A number becomes a text in one
call, with no array to size first.

They need no operating system and no heap. That is why they exist: without an operating
system GCC's `<charconv>` does not compile, not even for whole numbers.

On Linux the standard library's functions are as fast as these for some numbers, take
about half the time for others, and an eighth for a text built to be slow ([all
measured](README.md#benchmarks)). Where that matters, use `std::to_chars` and
`std::from_chars`, and compare the returned `ptr` with the end of your text. For reading
alone there is also fast_float, headers with no heap; it writes no numbers.

## A first program

<!-- example: examples/charconv_first.cpp -->
```cpp
// Adds up what somebody typed, and says what was wrong with the rest: charconv_first 12.50 7
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/charconv/floating.hpp>

namespace cc = vtr::charconv;

int main(int argc, char** argv) {
  if (argc < 2)
    return std::fputs("usage: charconv_first NUMBER...\n", stderr), 1;
  double sum = 0;
  bool good = true;
  for (const char* typed : std::span(argv, argc).subspan(1))
    if (const auto amount = cc::to_double(typed)) {
      sum += *amount;
    } else {
      std::fprintf(stderr, "\"%s\": %s\n", typed, cc::describe(amount.error()));
      good = false;
    }
  if (!std::isfinite(sum)) // each was a number, and all of them together are too much
    return std::fputs("the sum is out of range\n", stderr), 1;
  std::printf("sum: %s\n", cc::fixed(sum, 2).c_str());
  if (std::fflush(stdout) != 0) // a full disk, behind a > on the command line
    return std::perror("the sum cannot be written"), 1;
  return good ? 0 : 1;
}
```

<!-- output: examples/charconv_first.out -->
```text
$ ./charconv_first 12.50 7 .25
sum: 19.75
$ ./charconv_first 12.50 7 .25 3,20 12x '' 1e999 > sum.txt
"3,20": invalid number
"12x": invalid number
"": invalid number
"1e999": number out of range
$ cat sum.txt
sum: 19.75
$ ./charconv_first 1e308 1e308
the sum is out of range
```

`to_double` returns a `std::expected`: the number, or why there is none. `describe` has a
text for each of the two reasons. `to_double` takes `-3.5`, `.25`, `5.` and `1.5e-3`, with
a point and never a comma. Two numbers that are in range can have a sum that is not, so
the program asks `std::isfinite` before it shows one. `fixed(sum, 2)` is the number with
two digits after the point, up to 1e17. A `double` holds about 15 digits: count money in
cents, as whole numbers. Link `vtr::charconv`.

The program adds up what it can, and ends with status 1 when it left something out. What
it left out goes to standard error, so that `$(...)` in a script gets the sum alone.

In a longer text, such as `12.5 kg`, find the end of the number yourself and give the
function that part: `to_double(typed.substr(0, typed.find(' ')))` for a
`std::string_view`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take a port from a settings file

The type that you ask for is the range that you accept: a port is a `std::uint16_t`, so
70000 and -1 are refused without a comparison of your own. In a type without negative
numbers a `-` is no part of a number.

<!-- example: examples/charconv_settings.cpp#port -->
```cpp
// The port that the text names, or 0 after saying what is wrong with it.
std::uint16_t port_from(const char* text) {
  const auto port = cc::to_integer<std::uint16_t>(text);
  if (port && *port != 0)
    return *port;
  std::printf("port \"%s\": %s\n", text, port ? "0 is no port" : cc::describe(port.error()));
  return 0;
}
```

This function got `8080`, `08080`, `80x`, `80` with a space before it, `-1`, `70000` and
`0`. The last line comes from the clock in the next section:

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

## Write a number

`digits(value, 2)` writes a whole number with at least two digits, and zeros in front
where it has fewer:

<!-- example: examples/charconv_settings.cpp#clock -->
```cpp
void print_time_of_day(unsigned seconds) {
  std::printf("%s:%s:%s\n", cc::digits(seconds / 3600 % 24, 2).c_str(),
              cc::digits(seconds / 60 % 60, 2).c_str(), cc::digits(seconds % 60, 2).c_str());
}
```

A line of a server's log has all kinds: a number in hexadecimal, a time, and what `printf`
writes well enough by itself.

<!-- example: examples/charconv_requests.cpp#line -->
```cpp
struct request {
  std::uint32_t id;
  const char* path;
  unsigned status;
  double milliseconds;
};

void log(const request& r) {
  std::printf("%s %s -> %u in %s ms\n", cc::hex(r.id, 8).c_str(), r.path, r.status,
              cc::fixed(r.milliseconds, 1).c_str());
}
```

| Call | Header `<vtr/charconv/...>` | What it writes |
|---|---|---|
| `cc::digits(7, 2)` | `integer.hpp` | `07`; without the 2, `7` |
| `cc::hex(0xc0ffeeu, 8)` | `hex.hpp` | `00c0ffee`; without the 8, `c0ffee`. Unsigned types only |
| `cc::fixed(2.0 / 3, 2)` | `floating.hpp` | `0.67` |
| `cc::shortest(0.1)` | `floating.hpp` | `0.1`: [the same number](#get-the-same-number-back) when it is read again. A `float` or a `double` |

Each gives you an object that holds the characters, on the stack, with room for every
value of its type: none can be too long. `std::cout << cc::fixed(x, 2)` writes it, a
`printf` takes its `c_str()`, and `std::format` its `view()`, a `std::string_view`. To
keep a text, keep the object: `const auto price = cc::fixed(x, 2);` holds the characters,
but a `const char*` or a view made in that place points to characters that are gone after
the line. Clang warns of it; GCC 14 says nothing. `std::string(cc::fixed(x, 2))` copies
them into a string.

The number of digits is yours to choose: 0 to 17 for `fixed`, 1 to 20 for `digits`, 1 to
16 for `hex`. One outside its range is a mistake in the program and ends it, so check one
that somebody typed:

<!-- example: examples/charconv_requests.cpp#typed -->
```cpp
void with_as_many_digits(double value, const char* typed) {
  const auto places = cc::to_integer<int>(typed);
  if (places && *places >= 0 && *places <= cc::max_places)
    std::printf("%s ms\n", cc::fixed(value, *places).c_str());
  else
    std::printf("\"%s\": give a number from 0 to %d\n", typed, cc::max_places);
}
```

Here the numbers typed were `3` and `99`:

<!-- output: examples/charconv_requests.out -->
```text
00c0ffee / -> 200 in 0.4 ms
00c0ffef /report -> 200 in 1234.5 ms
00c0fff0 /nowhere -> 404 in 0.0 ms
0.437 ms
"99": give a number from 0 to 17
```

From 1e17 on, `fixed` rounds to 15 digits and adds an exponent: `1e+300`, and not 301
digits. Such a text is for people: read again, it may be another number.

To write into an array of your own, there are `format_integer`, `format_hex`,
`format_fixed`, `format_double` and `format_float`. They return how many characters they
wrote, and add no zero at the end. The first three return 0 when the array is too small;
the last two take only one that has room for every value. `format_fixed` writes all 301
digits if you want them.

## Get the same number back

A file or a message must often give back exactly the number that went in. Fifteen digits
are sometimes too few, and seventeen look bad. `shortest` writes the fewest that are still
the same number:

<!-- output: examples/charconv_same_number.out -->
```text
15 digits 0.1                    the same
17 digits 0.10000000000000001    the same
shortest  0.1                    the same
15 digits 0.3                    ANOTHER NUMBER
17 digits 0.30000000000000004    the same
shortest  0.30000000000000004    the same
a float   0.1
a double  0.10000000149011612
```

A `float` needs fewer digits than the same number as a `double`. The last two lines come
from here:

<!-- example: examples/charconv_same_number.cpp#float -->
```cpp
const float gain = 0.1f;
std::printf("a float   %s\n", cc::shortest(gain).c_str());
std::printf("a double  %s\n", cc::shortest(double{gain}).c_str()); // the same number
```

Read the text of a `float` with `to_float`: by way of `to_double`, a long text can come
out one step beside the right `float`.

`shortest` writes the way `std::to_chars` does, with an exponent wherever that is shorter:
100000 comes out as `1e+05`. That is right for a file that a program reads; for people use
`fixed`.

## When it goes wrong

`to_integer`, `to_double`, `to_float` and `hex_to_integer` give one of two errors and
never throw:

| `amount.error()` | What the text was |
|---|---|
| `cc::error::invalid` | no number, or more than a number: empty, a space, `3,20`, `+1`, `0x10`, `nan`, and `1` with the line end that `fgets` leaves |
| `cc::error::out_of_range` | a number, but outside the type: 300 or -200 for 8 bits |

A number too close to zero for its type, such as `1e-400`, is no error: it becomes 0.

**Text from strangers:** limit how long a number may be. 32 characters are enough for
every `double` in its shortest form. One of up to nineteen digits took 7 to 29 ns to read
(a Ryzen 9 5950X), however large or small the number is. With more digits, a few take
longer, and a stranger can send only those: 2 µs for twenty digits, 15 µs for 800 ([more numbers](README.md#known-hazards)).

`to_double` and `shortest` use less than 512 bytes of stack. `fixed`, and `to_double` for
a text of more than nineteen digits, may use 1.3 KB. That matters on a microcontroller.

A NaN or an infinity is `nan`, `inf` or `-inf`, a text that does not read back.
`format_double` and `format_float` end the program instead: they promise a text that reads
back, and these have none.

`fixed` rounds the number that the `double` really is. 1.005 is a little less than that,
so with two digits it is `1.00`, as `printf` has it too. A number exactly in the middle
goes to the even digit: 0.125 is `0.12`, and 0.375 is `0.38`. A small negative number
keeps its sign: -0.001 is `-0.00`. The first program may add up a form; books that must
agree to the cent count in whole cents.

## Testing your program

Nothing has to be replaced: these are plain functions of their arguments. The answers are
the same without an operating system. A test compares some 470 of them, on each kind of
board that vtr boots on, with exact arithmetic:

<!-- expected: ../../../CMakeLists.txt#charconv_values_qemu -->
```text
charconv values ok
```

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The conversions are complete and tested against exact arithmetic, and vtr's own web server
uses them. Not there: a call that finds the number at the front of a longer text, a
formatter for `std::format`, and a line of several numbers in one object.
