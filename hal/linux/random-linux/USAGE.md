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
from a generator that was seeded here: `linux_source.fill(key)` fills a `std::array` or a
`std::span` of `std::byte`. The generator is for the many small numbers, such as the
letters below.

**Look at the answer.** `seed_from`, `make_key` and `fill` are `false` when Linux refuses,
and throw nothing. A program that goes on regardless has numbers that everybody can guess.
Linux refuses where a sandbox forbids the call `getrandom`, for one.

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

int main() {
  vtr::random::getrandom_source linux_source;
  vtr::random::generator luck(vtr::random::key{0, 0}); // the same for everybody, until seeded
  if (!vtr::random::seed_from(linux_source, luck)) {
    std::puts("Linux gives no random numbers, so there is no Wi-Fi today");
    return 1;
  }
  constexpr std::string_view letters = "abcdefghjkmnpqrstuvwxyz23456789"; // no l, i, o, 0, 1
  for (const char* day : {"Friday", "Saturday", "Sunday"}) {
    std::printf("%-9s ", day);
    for (int i = 0; i < 12; ++i)
      std::putchar(letters[luck.below(static_cast<std::uint32_t>(letters.size()))]);
    std::puts("");
  }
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

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does its one task. What is missing is that a failure cannot be overlooked.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::random::generator luck(vtr::random::key{0, 0}); // the same for everybody, until seeded`
  breaks 2: a generator can be used before it has a secret, and nothing says so. Wanted:
  `auto luck = vtr::random::generator::from(linux_source);`, which throws when Linux
  refuses.
- Held by the release check: `tests/getrandom_test.cpp`.
