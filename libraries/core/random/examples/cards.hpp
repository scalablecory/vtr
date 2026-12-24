// A pack of cards and a fair way to shuffle it.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/random/generator.hpp>

// guide: shuffle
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
// guide: end
