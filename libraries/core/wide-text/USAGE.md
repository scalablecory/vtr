# wide-text: a number of 256 bits, printed and typed in

`std::printf` has no letter for a number of 256 bits, and `std::from_chars` does not know
one. This library writes the numbers of [`wide`](../wide/USAGE.md) as text and reads them
back. It is apart from `wide` because it needs [`charconv`](../charconv/USAGE.md), and who
only calculates does not.

For a number of up to 64 bits you do not need it: take `charconv`, or the standard
library.

## A first program

A bank account's number (IBAN) carries its own check. Move its first four characters to
the end, then write each letter as a number, 10 for A to 35 for Z. All of it is now one
number of up to 66 digits, and leaves 1 when it is divided by 97. Most programs do that
piece by piece, since no built-in type holds it:

<!-- example: examples/wide_typed.cpp -->
```cpp
// Is there a wrong digit in this account number? An IBAN is checked so: its first four
// characters go to the end, each letter becomes a number (A is 10, Z is 35), and the whole,
// too long for 64 bits, leaves 1 when it is divided by 97.
//
//   wide_typed 3214282912345698765432161182
#include <cstdio>
#include <vtr/wide/text.hpp>

namespace wide = vtr::wide;

void check(const char* typed) {
  const auto number = wide::from_text<wide::uint256>(typed);
  if (!number) {
    std::printf("\"%s\": %s\n", typed, vtr::charconv::describe(number.error()));
    return;
  }
  const bool correct = *number % 97 == 1;
  std::printf("%s: %s\n", wide::text(*number).c_str(), correct ? "correct" : "a wrong digit");
}

int main(int count, char** words) {
  if (count > 1) {
    check(words[1]);
    return 0;
  }
  check("3214282912345698765432161182"); // GB82 WEST 1234 5698 7654 32: W is 32
  check("3214282912345698765432161128"); // two digits swapped
  check("32142829 12345698765432161182");
  check("");
  check("1000000000000000000000000000000000000000000000000000000000000000000000000000000");
}
```

<!-- output: examples/wide_typed.out -->
```text
3214282912345698765432161182: correct
3214282912345698765432161128: a wrong digit
"32142829 12345698765432161182": invalid number
"": invalid number
"1000000000000000000000000000000000000000000000000000000000000000000000000000000": number out of range
```

`from_text` reads all of the text or refuses it. `wide::text(number)` is an object that
holds the characters, and `c_str()` gives them to `printf`; it is a `std::string_view`
too. Include `<vtr/wide/text.hpp>` and link `vtr::wide-text`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## A long constant, and any width

A compiler takes no literal of 39 digits. It reads a text, though:

<!-- example: examples/wide_constant.cpp#constant -->
```cpp
constexpr auto lucas = wide::from_text<wide::Int<192>>("170141183460469231731687303715884105727");
static_assert(lucas == (wide::Int<192>(1) << 127) - 1); // checked while compiling

int main() { std::printf("%s\n%s\n", wide::text(*lucas).c_str(), wide::text(-*lucas).c_str()); }
```

<!-- output: examples/wide_constant.out -->
```text
170141183460469231731687303715884105727
-170141183460469231731687303715884105727
```

`from_text` and `text` know every width. A `-` in front is right for the `Int`s only; a
`+`, a space, a comma and an exponent are refused everywhere.

## When it goes wrong

`number.error()` is one of `charconv`'s, `vtr::charconv::error`:

- **`error::invalid`**: something is no digit, or the text is empty.
- **`error::out_of_range`**: digits only, but the number needs more bits than its type
  has.

And beside these:

- **A view of a text that is gone:** `std::string_view v = wide::text(x);` keeps no
  characters. Write `const auto digits = wide::text(x);` and use that.
- **More than 832 bits**: `wide::text` does not compile. `to_chars`, in `wide`, writes any
  width into an array of yours.

Nothing throws, and nothing allocates. There is no hexadecimal, and no `std::formatter`:
write `std::format("{}", wide::text(x).view())`.

## Testing your program

These are plain functions, with nothing to replace, and a `static_assert` can hold a test:
`static_assert(wide::text(wide::int128(-7)) == "-7");`. A text from a stranger may be as
long as you let it be; every character is looked at, so limit the length first.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Widths from 64 to 832 bits are tested, as a 64-bit and as a 32-bit processor calculates
them, and the reader is fuzzed. Not there: hexadecimal, and a call that finds the number
at the front of a longer text.
