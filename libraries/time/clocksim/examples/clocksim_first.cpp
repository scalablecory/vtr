// Lets three oscillators run for a week, and says how far off a clock on each would be.
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/clocksim/clocksim.hpp>

namespace clocksim = vtr::clocksim;

int main() {
  // y0: how fast it runs at the start. q1, q2: how it jitters, and how its rate wanders.
  const clocksim::oscillator_params watch{.y0 = 5e-6, .noise = {.q1 = 1e-18, .q2 = 1e-19}};
  const clocksim::oscillator_params phone{.y0 = 5e-7, .noise = {.q1 = 1e-20, .q2 = 1e-22}};
  const clocksim::oscillator_params oven{.y0 = 1e-9, .noise = {.q1 = 1e-24, .q2 = 1e-29}};

  std::puts("                 after an hour     a day           a week");
  std::uint64_t seed = 1; // another seed is another oscillator of the same kind
  for (const auto& [name, kind] :
       {std::pair("watch crystal", watch), std::pair("phone (TCXO)", phone),
        std::pair("oven (OCXO)", oven)}) {
    clocksim::oscillator clock(kind, seed++);
    std::printf("%-14s", name);
    for (int minute = 1; minute <= 7 * 24 * 60; ++minute) {
      clock.step(60);
      if (minute == 60 || minute == 24 * 60 || minute == 7 * 24 * 60)
        std::printf("%+13.6f s", clock.phase());
    }
    std::puts("");
  }
}
