// Tests the shuffle with ten thousand packs, the same ones each time.
#include "cards.hpp"

#include <algorithm>
#include <cstdio>

using namespace vtr;

// guide: test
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
// guide: end
