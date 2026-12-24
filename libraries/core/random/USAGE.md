# random: numbers that nobody can guess

A die, a shuffled pack, a delay that is different each time, a code on a ticket that
nobody can forge. `vtr::random` draws one secret from the real chance that your system
collects, and makes as many numbers from it as you like. Whoever sees your numbers cannot
tell the next one. For a test you give it a secret of your own, and it repeats itself
exactly, with every compiler and on every machine.

## A first program

<!-- example: examples/random_example.cpp -->
```cpp
// Six throws of a die.
#include <cstdio>
#include <vtr/random/generator.hpp>

using namespace vtr;

int main() {
  // Gives the same throws each time, for this page. A game takes real chance from its
  // system: on Linux, random::getrandom_source chance;
  random::seeded_source chance(2026);

  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    return 1; // no chance to be had, so no game

  // Key number 1 is for the dice alone.
  random::generator dice(random::derive(secret, 1));

  for (int i = 0; i < 6; ++i)
    std::printf("%d\n", static_cast<int>(dice.between(1, 6)));
}
```

<!-- output: examples/random_example.out -->
```text
4
3
3
1
3
4
```

There are three steps. A **source** gives real chance, slowly, and can fail. A **key** is
a secret made from it, once, when the program starts. A **generator** makes the numbers,
quickly, and cannot fail.

**Use a key for one thing only.** `derive` makes as many keys from your secret as you have
uses, each with a number that you choose, and the secret itself does nothing else. If you
gave the same key to a generator and to the ticket codes further down, each ticket would
tell its owner one of the generator's next numbers.

`between(1, 6)` includes both ends, and `below(6)` gives 0 to 5. Each value is exactly as
likely as the others, which `next() % 6` does not give you. `between` takes any two
`int64_t`, and `below` a number of 32 bits. An empty range is not noticed: `between(6, 1)`
gives 6, and `below(0)` gives 0.

Link `vtr::random`, and for the source one of these:

| Where | Source | From |
|---|---|---|
| Linux | `random::getrandom_source` | [`vtr::random-linux`](../../../hal/linux/random-linux/README.md), `<vtr/random/getrandom.hpp>` |
| Windows | `random::bcrypt_source` | [`vtr::random-windows`](../../../hal/windows/random-windows/USAGE.md), `<vtr/random/bcrypt.hpp>` |
| Linux and Windows, one program | `random::system_source` | `vtr::random-system`: one of these two, `<vtr/random/system.hpp>` |
| a PC without an operating system | `platform::cpu_entropy` | [`x86_64-uefi`](../../../platforms/x86_64-uefi/README.md) |
| a test, and this page | `random::seeded_source` | here; **it is not secret** |

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Shuffle, and keep things apart

<!-- example: examples/cards.hpp#shuffle -->
```cpp
using pack = std::array<int, 32>;

inline pack new_pack() {
  pack cards{};
  for (int i = 0; i < 32; ++i)
    cards[static_cast<std::size_t>(i)] = i;
  return cards;
}

// Each order is as likely as any other: the last card changes places with one of all, the
// one before it with one of the rest, and so on.
inline void shuffle(pack& cards, vtr::random::generator& luck) {
  for (std::uint32_t left = 32; left > 1; --left)
    std::swap(cards[left - 1], cards[luck.below(left)]);
}
```

<!-- example: examples/random_cards.cpp#tables -->
```cpp
void deal(const char* table, random::generator& luck) {
  pack cards = new_pack();
  shuffle(cards, luck);
  std::printf("%s:", table);
  for (std::size_t i = 0; i < 5; ++i) {
    const int card = cards[i];
    std::printf(" %c%c", "SHDC"[card / 8], "789TJQKA"[card % 8]);
  }
  std::printf("\n");
}

int main() {
  random::seeded_source chance(2026);
  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    return 1;
  random::generator house(random::derive(secret, 1));

  random::generator window = house.fork(); // a generator of its own for each table
  random::generator corner = house.fork();
  deal("window", window);
  deal("corner", corner);
  deal("window", window);
}
```

<!-- output: examples/random_cards.out -->
```text
window: SQ SJ HT SK S9
corner: H7 DK HT DQ HA
window: SK CK CA DA DK
```

`fork()` makes a generator of its own for each table, 24 bytes large. If one table plays a
round more, the cards at the other stay the same, which is what you want when you repeat a
game to find a mistake. And whoever sees the cards at one table learns nothing about the
other. A generator belongs to one thread: fork one for each before you start them.

## Make a code that only you can check

The other use of a key: mix it with something, and you get a number that only someone with
the key can compute. So a cloakroom needs no list of the tickets it gave out:

<!-- example: examples/random_cloakroom.cpp#cloakroom -->
```cpp
class cloakroom {
public:
  explicit cloakroom(random::key secret) : secret_(secret) {}

  // The code printed on the ticket for this hook. Nobody finds it without the secret.
  [[nodiscard]] std::uint64_t code_for(std::uint64_t hook) const {
    return random::siphash24_words(secret_, {hook});
  }
  [[nodiscard]] bool is_ours(std::uint64_t hook, std::uint64_t code) const {
    return code == code_for(hook);
  }

private:
  random::key secret_;
};

int main() {
  random::seeded_source chance(2026);
  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    return 1;
  const cloakroom tonight(random::derive(secret, 1)); // one secret, a key for each night
  const cloakroom tomorrow(random::derive(secret, 2));

  const std::uint64_t code = tonight.code_for(17);
  std::printf("hook 17: %016llx\n", static_cast<unsigned long long>(code));
  std::printf("hook 17 with it: %s\n", tonight.is_ours(17, code) ? "your coat" : "no");
  std::printf("hook 18 with it: %s\n", tonight.is_ours(18, code) ? "your coat" : "no");
  std::printf("hook 17 tomorrow: %s\n", tomorrow.is_ours(17, code) ? "your coat" : "no");
}
```

<!-- output: examples/random_cloakroom.out -->
```text
hook 17: 9d4c0060c38da60d
hook 17 with it: your coat
hook 18 with it: no
hook 17 tomorrow: no
```

If the codes must still work after the program has started again, keep the key: its two
numbers are `secret.k0` and `secret.k1`. A new key makes all old codes worthless.

`siphash24_words` takes numbers, and `siphash24` takes bytes, as from
`std::as_bytes(std::span(name))`. Each night has a derived key, so that a code from one is
worth nothing on another. For a hash table that strangers can put entries into,
`siphash13` is enough and quicker: 4.5 ns against 7.7 for one number, and about half the
work for a long text.

A code has 64 bits. That is plenty for a ticket. For passwords, signatures and keys that
must hold for years, use [`vtr::crypto`](../../security/crypto/README.md).

## When it goes wrong

<!-- example: examples/random_no_chance.cpp#broken -->
```cpp
struct broken_chip {
  bool fill(std::span<std::byte>) { return false; } // it has nothing to give
};

int main() {
  broken_chip chance;
  random::key secret{0, 0};
  if (!random::make_key(chance, secret))
    std::printf("no chance to be had, the secret is still 0, 0\n");

  random::generator ada(random::key{1, 2});
  random::generator bob = ada; // a copy: he will throw what she throws
  three_throws("Ada", ada);
  three_throws("Bob", bob);
}
```

<!-- output: examples/random_no_chance.out -->
```text
no chance to be had, the secret is still 0, 0
Ada: 6 6 2
Bob: 6 6 2
```

- **The source fails.** `make_key` returns `false`, and the compiler warns if you do not
  look. The key is then what you wrote, and `0, 0` is no secret: end the program, or try
  again later.
- **A generator is copied.** Both go on with the same numbers, and nothing warns. Pass it
  as `random::generator&`, and use `fork()` where you want two.
- **The program calls the system's `fork()`**, which has only the name in common with the
  generator's. Then parent and child have the same generator and the same keys, and draw
  the same numbers. Make a new key in the child.
- **`seeded_source` in a finished program.** Its numbers look like any others, and so do
  those from a key with numbers you wrote down. Search for both before you ship.

A `random::key` has no default value, so a settings struct with one does not compile until
somebody supplies it.

## Testing your program

Write your code so that it takes a `random::generator&`, as `shuffle` does. Then a test
can try ten thousand packs, and always the same ones:

<!-- example: examples/random_cards_test.cpp#test -->
```cpp
int main() {
  int broken = 0;
  std::array<int, 32> on_top{}; // how often each card came to lie first
  for (std::uint64_t seed = 0; seed < 10'000; ++seed) {
    random::generator luck(random::key{seed, 0});
    pack cards = new_pack();
    shuffle(cards, luck);
    ++on_top[static_cast<std::size_t>(cards[0])];

    std::ranges::sort(cards);
    if (cards != new_pack())
      ++broken; // a card is missing, or there twice
  }
  const auto [rarest, commonest] = std::ranges::minmax(on_top);
  std::printf("%d broken packs; each card was first %d to %d times\n", broken, rarest, commonest);
}
```

<!-- output: examples/random_cards_test.out -->
```text
0 broken packs; each card was first 283 to 350 times
```

With 32 cards, each should be first about 312 times.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's network code takes its secrets and delays from here. For a simulation that needs
numbers by the billion and no secrecy, `std::mt19937_64` is faster: `between(1, 6)` took
8.7 ns and the standard's die 2.7 ([README](README.md#benchmarks)). There are only whole
numbers here, no fractions and no bell curve.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `random::key secret{0, 0};` breaks 3: a secret that is none must be written down first,
  and stays if nobody looks at the answer. Wanted: `const auto secret =
  random::make_key(chance);`, which throws when there is no chance to be had.
- `random::generator bob = ada; // a copy: he will throw what she throws` breaks 3: wanted
  that this does not compile, and `ada.copy()` for a test that means it.
- `std::printf("%d\n", static_cast<int>(dice.between(1, 6)));` breaks 1: the answer is
  always 64 bits wide. Wanted: `dice.between(1, 6)` gives an `int`.
- `std::swap(cards[left - 1], cards[luck.below(left)]);` breaks 4: a generator does not
  fit the standard's `std::shuffle` and distributions, so everybody writes this loop.
  Wanted: `std::ranges::shuffle(cards, luck);`.
