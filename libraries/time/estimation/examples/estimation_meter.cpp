// Finds out what each appliance draws from the one meter of the house.
#include <cstdint>
#include <cstdio>
#include <random>
#include <vtr/estimation/regression.hpp>

namespace estimation = vtr::estimation;

int main() {
  std::mt19937 random(1);
  // The house: what the meter shows with these three switched on.
  const auto meter = [&](double fridge, double kettle, double lamp) {
    return 45 + 120 * fridge + 2000 * kettle + 9 * lamp + double(random() % 11) - 5;
  };

  // guide: meter
  // Four unknowns, all 0 at first, and no idea how large; nothing is forgotten (1.0).
  estimation::rls<4> watts({}, 1e8, 1.0);

  for (int minute = 1; minute <= 1000; ++minute) {
    const std::uint32_t on = random() % 8; // which of the three are on
    const double fridge = on & 1, kettle = on >> 1 & 1, lamp = on >> 2;
    watts.update({{1, fridge, kettle, lamp}}, meter(fridge, kettle, lamp));
    if (minute == 10 || minute == 100 || minute == 1000) {
      const auto& each = watts.theta();
      std::printf("%4d minutes: always on %.0f W, fridge %.0f W, kettle %.0f W, lamp %.1f W\n",
                  minute, each[0], each[1], each[2], each[3]);
    }
  }
  // guide: end
}
