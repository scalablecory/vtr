# random-windows: secrets from Windows' own generator

[`random`](../../../libraries/core/random/USAGE.md) makes numbers that nobody can guess,
if you give it one good secret at the start. On Windows, take that secret from here. If
you need a few random bytes and no generator, call `BCryptGenRandom` yourself: it is one
call.

## What you get

Link `vtr::random-windows`. It has one type, `random::bcrypt_source`, which fills a buffer
from the generator that Windows keeps for everybody. It needs no setup, holds nothing, and
any thread may use it. Keying a generator takes 51 ns; the first time in a program took
336 µs in a try, because Windows loads its generator then ([README](README.md)).

**A program for Linux too** links `vtr::random-system` and takes `random::system_source`
from `<vtr/random/system.hpp>`. On Windows, that is this one.

**Take keys from here directly,** not from a generator that was seeded here: a key for
encryption, or one that is kept for long. `fill` writes into your buffer. The generator is
for the many small numbers, such as the codes below.

**Look at the answer.** `seed_from`, `make_key` and `fill` are `false` when Windows
refuses, and throw nothing. A program that goes on regardless has numbers that everybody
can guess.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/bcrypt_example.cpp -->
```cpp
// Codes for gift vouchers that nobody can guess: the secret comes from Windows, once, and a
// generator makes every code from it.
#include <cstdio>
#include <vtr/random/bcrypt.hpp>
#include <vtr/random/generator.hpp>

int main() {
  vtr::random::bcrypt_source windows;
  vtr::random::generator codes(vtr::random::key{0, 0}); // the same codes for all, until seeded
  if (!vtr::random::seed_from(windows, codes)) {
    std::puts("Windows gives no random numbers, so there are no vouchers today");
    return 1;
  }
  for (int i = 0; i < 3; ++i)
    std::printf("voucher %016llx\n", static_cast<unsigned long long>(codes.next()));
}
```

The codes, `...` here, are different each time:

<!-- output: examples/bcrypt_example.out -->
```text
voucher ...
voucher ...
voucher ...
```

In a test, give the generator a `random::seeded_source` in place of this one, and it
repeats itself.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It does its one task. What is missing is that a failure cannot be overlooked.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::random::generator codes(vtr::random::key{0, 0}); // the same codes for all, until seeded`
  breaks 2: a generator can be used before it has a secret, and nothing says so. Wanted:
  `auto codes = vtr::random::generator::from(windows);`, which throws when Windows refuses.
