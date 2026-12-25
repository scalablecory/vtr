// Six throws of a die.
#include <cstdio>
#include <vtr/random/generator.hpp>

using namespace vtr;

int main() {
  random::seeded_source chance(2026); // the same throws each time, for this page
  random::generator dice(random::make_key(chance));

  for (int i = 0; i < 6; ++i)
    std::printf("%d\n", dice.between(1, 6));
}
