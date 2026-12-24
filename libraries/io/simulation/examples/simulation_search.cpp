// A thousand evenings on a good radio, to find the one that goes wrong.
#include "evening.hpp"

#include <optional>

namespace {

// guide: search
// The first of a thousand evenings on which one order does not make one pizza.
std::optional<std::uint64_t> bad_evening(bool careful) {
  for (std::uint64_t seed = 1; seed <= 1000; ++seed)
    if (evening(seed, 0.01, careful) != 1)
      return seed;
  return std::nullopt;
}
// guide: end

} // namespace

int main() {
  // guide: main
  aloud = false;
  if (const auto seed = bad_evening(false)) {
    std::printf("evening %d goes wrong. Once more, aloud:\n", static_cast<int>(*seed));
    aloud = true;
    std::printf("pizzas: %d\n", evening(*seed, 0.01, false));
    aloud = false;
  }
  if (!bad_evening(true))
    std::puts("a careful shop: 1000 good evenings");
  // guide: end
}
