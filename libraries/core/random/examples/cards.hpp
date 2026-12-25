// A pack of cards in an order that nobody knows.
#pragma once

#include <algorithm>
#include <array>
#include <numeric>
#include <vtr/random/generator.hpp>

// guide: shuffle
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
// guide: end
