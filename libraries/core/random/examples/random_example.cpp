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
