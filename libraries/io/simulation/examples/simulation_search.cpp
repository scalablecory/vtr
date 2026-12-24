// A thousand evenings on a good radio, to find the one that goes wrong.
#include "evening.hpp"

#include <optional>

namespace {

// guide: search
// The first of a thousand evenings with two pizzas for one order, or thanks for none.
std::optional<std::uint64_t> bad_evening(sim::datagram_config weather, bool careful) {
  for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
    const outcome seen = evening(seed, weather, careful);
    if (seen.pizzas > 1 || (seen.thanked && seen.pizzas == 0))
      return seed;
  }
  return std::nullopt;
}
// guide: end

} // namespace

int main() {
  // guide: main
  const sim::datagram_config mild{.latency = time::milliseconds(80), .loss = 0.01};
  aloud = false;
  if (const auto seed = bad_evening(mild, false)) {
    std::printf("evening %d goes wrong. Once more, aloud:\n", static_cast<int>(*seed));
    aloud = true;
    std::printf("pizzas: %d\n", evening(*seed, mild, false).pizzas);
  }
  // guide: end

  // guide: cured
  const sim::datagram_config foul{.latency = time::milliseconds(80),
                                  .jitter = time::seconds(2), // messages overtake each other
                                  .loss = 0.3,
                                  .duplicate = 0.3};
  aloud = false;
  for (const auto& weather : {mild, foul})
    if (const auto seed = bad_evening(weather, true)) {
      std::printf("evening %d still goes wrong\n", static_cast<int>(*seed));
      return 1;
    }
  std::puts("a careful shop: 2000 good evenings");
  // guide: end
}
