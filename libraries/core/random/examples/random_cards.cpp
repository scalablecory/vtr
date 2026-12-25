// Two tables play cards, and neither changes the luck of the other.
#include "cards.hpp"

#include <cstdio>
#include <span>

using namespace vtr;

// guide: tables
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
// guide: end
