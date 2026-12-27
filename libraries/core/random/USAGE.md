# random: numbers that nobody can guess

A die, a shuffled pack, a delay that is different each time, a code on a ticket that
nobody can forge. `vtr::random` draws one secret from the real chance that your system
collects, and makes as many numbers from it as you like. Whoever sees your numbers cannot
tell the next one. For a test you give it a secret of your own, and it gives the same
numbers again, with every compiler and on every machine.

## A first program

<!-- example: examples/random_example.cpp -->
```cpp
// Six throws of a die.
#include <cstdio>
#include <vtr/random/generator.hpp>

using namespace vtr;

int main() {
  random::seeded_source chance(2026); // the same throws each time, for this page
  auto dice = random::generator::from(chance);

  for (int i = 0; i < 6; ++i)
    std::printf("%d\n", dice.between(1, 6));
}
```

<!-- output: examples/random_example.out -->
```text
5
2
3
1
1
5
```

A **source** gives real chance, slowly, and can fail. A **generator** takes its secret
from there once, when the program starts, and makes the numbers from it, quickly. `from`
throws if the source has nothing to give, so there is no generator without a secret, and
one that is there cannot fail.

`between(1, 6)` includes both ends, and `below(6)` gives 0 to 5. Each value is exactly as
likely as the others, which `next() % 6` does not give you. `between` takes any two whole
numbers of one type and answers in that type, and `names[luck.below(names.size())]` is one
name of all. An empty range is not noticed: `between(6, 1)` gives 6, and `below(0)` gives
0. Draw one number in a statement: in `play(dice.between(1, 6), dice.between(1, 6))` the
compiler chooses which is drawn first.

Link `vtr::random`. A real game replaces two lines: it includes `<vtr/random/system.hpp>`,
and its first line is `random::system_source chance;`. Nobody can repeat that one's
throws. These are the sources:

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
  std::iota(cards.begin(), cards.end(), 0);
  return cards;
}

inline pack shuffled_pack(vtr::random::generator& luck) {
  pack cards = new_pack();
  std::ranges::shuffle(cards, luck);
  return cards;
}
```

<!-- example: examples/random_cards.cpp#tables -->
```cpp
void deal(const char* table, random::generator& luck) {
  const pack cards = shuffled_pack(luck);
  std::printf("%s:", table);
  for (const int card : std::span(cards).first<5>())
    std::printf(" %c%c", "SHDC"[card / 8], "789TJQKA"[card % 8]);
  std::printf("\n");
}

int main() {
  random::seeded_source chance(2026);
  const random::key secret = random::make_key(chance);
  random::generator house(random::derive(secret, 1)); // key number 1 is for the cards alone

  random::generator window = house.fork(); // a generator of its own for each table
  random::generator corner = house.fork();
  deal("window", window);
  deal("corner", corner);
  deal("window", window);
}
```

<!-- output: examples/random_cards.out -->
```text
window: SJ S7 D9 HQ H9
corner: C7 CQ DK DT S9
window: ST C7 C8 H9 S8
```

A generator goes where the standard library wants one, so `std::ranges::shuffle` takes it,
and so do the distributions in `<random>`. What they make of its numbers is their own
affair: on Windows the same key deals other cards. `between` and `below` give the same
numbers everywhere.

`fork()` makes a generator of its own for each table, 24 bytes large. If one table plays a
round more, the cards at the other stay the same, which is what you want when you repeat a
game to find a mistake. And whoever sees the cards at one table learns nothing about the
other. A generator belongs to one thread: fork one for each before you start them.

**Use a key for one thing only.** `derive` makes as many keys from your secret as you have
uses, each with a number that you choose, and the secret itself does nothing else. If you
gave the same key to a generator and to the ticket codes below, each ticket would tell its
owner one of the generator's next numbers. So keep one list of these numbers for the whole
program: here 1 is for the cards, and the nights begin at 101.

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
  const random::key secret = random::make_key(chance);
  const cloakroom tonight(random::derive(secret, 101)); // one secret, a key for each night
  const cloakroom tomorrow(random::derive(secret, 102));

  const std::uint64_t code = tonight.code_for(17);
  std::printf("hook 17: %016llx\n", static_cast<unsigned long long>(code));
  std::printf("hook 17 with it: %s\n", tonight.is_ours(17, code) ? "your coat" : "no");
  std::printf("hook 18 with it: %s\n", tonight.is_ours(18, code) ? "your coat" : "no");
  std::printf("hook 17 tomorrow: %s\n", tomorrow.is_ours(17, code) ? "your coat" : "no");
}
```

<!-- output: examples/random_cloakroom.out -->
```text
hook 17: a6bd31d9c7385f63
hook 17 with it: your coat
hook 18 with it: no
hook 17 tomorrow: no
```

If the codes must still work after the program has started again, keep the key where you
would keep a password: its two numbers are `secret.k0` and `secret.k1`. A new key makes
all old codes worthless.

Both functions are in `<vtr/random/siphash.hpp>`. `siphash24_words` takes numbers of type
`std::uint64_t`, and `siphash24` takes bytes, as from `std::as_bytes(std::span(name))` for
a `std::string name`. (A literal in its place has one byte more, its closing 0.) Each
night has a derived key, so that a code from one is worth nothing on another. For a hash
table that strangers can put entries into, `siphash13` is enough and quicker: 4.5 ns
against 7.7 for one number, and about half the work for a long text.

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
  try {
    auto dice = random::generator::from(chance);
    three_throws("nobody", dice);
  } catch (const io_failure&) {
    std::printf("no chance to be had, so no game\n");
  }

  random::generator ada(random::key{1, 2});
  random::generator bob = ada.copy(); // he will throw what she throws
  three_throws("Ada", ada);
  three_throws("Bob", bob);
}
```

<!-- output: examples/random_no_chance.out -->
```text
no chance to be had, so no game
Ada: 6 6 2
Bob: 6 6 2
```

- **The source fails.** `generator::from` and `make_key` throw `vtr::io_failure`, which
  ends a program that does not catch it. Where nothing may throw,
  `make_key(chance, secret)` fills a key that you have and returns `false` instead: the
  key is then still what you wrote into it.
- **Two generators with one future.** `random::generator bob = ada;` does not compile, for
  Bob would throw what Ada throws, and two connections would wait equally long. Pass a
  `random::generator&`, use `fork()` where you want two, and `copy()` to repeat a game.
  `std::move(ada)` does compile, for a generator may move into its owner: do not draw from
  `ada` afterwards.
- **The program calls the system's `fork()`**, which has only the name in common with the
  generator's. Then parent and child have the same generator and the same keys, and draw
  the same numbers. Make a new key in the child.
- **`seeded_source` in a finished program.** Its numbers look like any others. Where your
  program makes its key from a source whose type a caller chooses, say
  `random::refuse_predictable<Source>();` (`<vtr/random/predictable.hpp>`): then a seeded
  one does not compile there. A key with numbers that you wrote down nobody notices.
- **A source of your own throws.** It must return `false` instead: `make_key` and the
  others that ask it are `noexcept` inside, so an exception ends the program.

A `random::key` has no default value, so a settings struct with one does not compile until
somebody supplies it.

## Testing your program

Write your code so that it takes a `random::generator&`, as `shuffled_pack` does. A test
can then try ten thousand packs, and always the same ones:

<!-- example: examples/random_cards_test.cpp#test -->
```cpp
int main() {
  int broken = 0;
  std::array<int, 32> on_top{}; // how often each card came to lie first
  for (std::uint64_t seed = 0; seed < 10'000; ++seed) {
    random::generator luck(random::key{seed, 0});
    pack cards = shuffled_pack(luck);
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
0 broken packs; each card was first 270 to 356 times
```

With 32 cards, each should be first about 312 times.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's network code takes its secrets and delays from here. The standard's
`std::random_device` is real chance too on the systems of today, but does not promise it,
and has no codes to check and nothing for a program without an operating system. For a
simulation that needs
numbers by the billion and no secrecy, `std::mt19937_64` is faster: `between(1, 6)` took
8.7 ns and the standard's die 2.7 ([README](README.md#benchmarks)). There are only whole
numbers here: for fractions and a bell curve, give the generator to one of the standard's
distributions.
