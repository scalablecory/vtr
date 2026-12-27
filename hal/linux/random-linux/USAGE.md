# random-linux: secrets from Linux's own generator

[`random`](../../../libraries/core/random/USAGE.md) makes numbers that nobody can guess,
if you give it one good secret at the start. On Linux, take that secret from here.

**You may not need either.** `arc4random_uniform(31)` of glibc 2.36 is one call that
cannot fail, and `getrandom` fills a buffer. But each asks Linux again, which takes some
300 ns. Take a generator when you need many numbers, or the same ones again in a test.

## What you get

Link `vtr::random-linux`. It has one type, `random::getrandom_source`, which fills a
buffer from the generator that Linux keeps for everybody. It needs no setup, holds
nothing, and any thread may use it; a generator belongs to one thread. Seeding a generator
takes as long, once ([README](README.md#benchmarks)).

**A program for Windows too** links `vtr::random-system` and takes `random::system_source`
from `<vtr/random/system.hpp>`. On Linux, that is this one.

**Take a key for encryption from here directly,** or one that is kept for long, and not
from a generator that was seeded here: `fill(key)` of the source fills a `std::array` or a
`std::span` of `std::byte`. The generator is for the many small numbers, such as the
letters below.

**Linux may refuse,** where a sandbox forbids the call `getrandom`, for one.
`generator::from` throws `vtr::io_failure` then, and there is no generator. `fill` answers
`false`: look at it, for the buffer then holds nothing that is secret.

**A program that starts while the machine boots may wait here** until Linux has collected
enough chance. After that it never waits.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/getrandom_example.cpp -->
```cpp
// This week's passwords for a café's guests: the secret comes from Linux, once, and a
// generator picks every letter with it.
#include <cstdio>
#include <string_view>
#include <vtr/random/generator.hpp>
#include <vtr/random/getrandom.hpp>

int main() try {
  auto luck = vtr::random::generator::from(vtr::random::getrandom_source{});
  constexpr std::string_view letters = "abcdefghjkmnpqrstuvwxyz23456789"; // no l, i, o, 0, 1
  for (const char* day : {"Friday", "Saturday", "Sunday"}) {
    std::printf("%-9s ", day);
    for (int i = 0; i < 12; ++i)
      std::putchar(letters[luck.below(letters.size())]);
    std::puts("");
  }
} catch (const vtr::io_failure&) {
  std::puts("Linux gives no random numbers, so there is no Wi-Fi today");
  return 1;
}
```

The passwords, `...` here, are different each time:

<!-- output: examples/getrandom_example.out -->
```text
Friday    ...
Saturday  ...
Sunday    ...
```

In a test, give the generator a `random::seeded_source` in place of this one, and it
repeats itself.

**After `fork()`, seed again in the child.** It has a copy of the generator, and both
would make the same passwords.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does its one task, in one line, and vtr's servers on Linux take their secrets from it.
