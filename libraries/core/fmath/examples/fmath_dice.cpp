// Is this die loaded, or was it luck? Each number should come up in a sixth of 600 rolls.
#include <array>
#include <cstdio>
#include <vtr/fmath/fmath.hpp>

// guide: luck
// How often a fair die is at least as uneven as this one was, from 0 to 1.
double luck(const std::array<int, 6>& came_up) {
  double rolls = 0;
  for (const int times : came_up)
    rolls += times;
  const double expected = rolls / 6;
  double unevenness = 0;
  for (const int times : came_up)
    unevenness += (times - expected) * (times - expected) / expected;
  return vtr::fmath::chi2_sf(unevenness, 5); // one less than there are numbers
}
// guide: end

int main() {
  std::printf("the red die:  %.3f\n", luck({93, 109, 98, 104, 88, 108}));
  std::printf("the blue die: %.6f\n", luck({79, 92, 101, 97, 88, 143}));
}
