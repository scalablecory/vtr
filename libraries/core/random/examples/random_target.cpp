// Target of decision 0256: what this library's guide should be able to show. Not built yet.
//
// A die, a pack of cards, and a cloakroom that knows its own tickets.
#include <algorithm>
#include <array>
#include <cstdio>
#include <numeric>
#include <span>
#include <vtr/random/generator.hpp>

using namespace vtr;

int main() {
  // The same games each time, for this page. A game takes real chance from its system:
  // random::system_source chance;
  random::seeded_source chance(2026);
  const auto secret = random::make_key(chance); // throws io_failure: no chance to be had

  random::generator dice(random::derive(secret, 1)); // key number 1 is for the dice alone
  for (int i = 0; i < 6; ++i)
    std::printf("%d ", dice.between(1, 6));
  std::printf("\n");

  std::array<int, 32> cards;
  std::iota(cards.begin(), cards.end(), 0);
  random::generator luck = dice.fork(); // a generator of its own for the cards
  std::ranges::shuffle(cards, luck);
  for (const int card : std::span(cards).first<5>())
    std::printf("%c%c ", "SHDC"[card / 8], "789TJQKA"[card % 8]);
  std::printf("\n");

  random::generator again = dice.copy(); // for a test that means it: the same throws
  std::printf("%d and %d\n", dice.between(1, 6), again.between(1, 6));
}
