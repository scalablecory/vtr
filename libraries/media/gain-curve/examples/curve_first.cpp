// How loud a sound comes out of three compressor settings, for how loud it went in.
#include <cstdio>
#include <vtr/gain_curve/compression.hpp>

using namespace vtr::gain_curve;

int main() {
  const compression gentle{.threshold_db = -30, .ratio = 2, .knee_db = 12, .range_db = 60};
  const compression firm{.threshold_db = -24, .ratio = 4, .knee_db = 6, .range_db = 60};
  const compression limiter{.threshold_db = -10, .ratio = 50, .knee_db = 0, .range_db = 60};

  std::puts("   in  gentle    firm  limiter");
  for (double level = -48; level <= 0; level += 8) {
    std::printf("%5.0f", level);
    for (const compression& c : {gentle, firm, limiter}) {
      const auto cut = reduction(c, level); // how many dB to take off
      if (!cut)
        return 1;
      std::printf("   %5.1f", level - *cut);
    }
    std::puts("");
  }
}
