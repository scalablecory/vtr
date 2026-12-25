// Is this die loaded, or was it luck? Each number should come up in a sixth of 600 rolls.
#include <cstdio>
#include <vtr/fmath/statistics.hpp>

int main() {
  // guide: luck
  const int red[] = {93, 109, 98, 104, 88, 108}; // how often each number came up
  const int blue[] = {79, 92, 101, 97, 88, 143};

  if (const auto fair = vtr::fmath::chi2_test(red))
    std::printf("the red die:  luck does this in %.4f of all cases\n", fair->p_value);
  if (const auto fair = vtr::fmath::chi2_test(blue))
    std::printf("the blue die: luck does this in %.4f of all cases\n", fair->p_value);
  // guide: end

  // guide: peas
  const int peas[] = {315, 101, 108, 32}; // round or wrinkled, yellow or green
  if (const auto mendel = vtr::fmath::chi2_test(peas, {9, 3, 3, 1}))
    std::printf("Mendel's 9:3:3:1: luck misses it by as much in %.2f of all cases\n",
                mendel->p_value);
  // guide: end
}
