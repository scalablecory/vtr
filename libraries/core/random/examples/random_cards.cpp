// Two tables play cards, and neither changes the luck of the other.
#include "cards.hpp"

#include <cstdio>

using namespace vtr;

// guide: tables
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
// guide: end
