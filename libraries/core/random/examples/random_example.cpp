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
