// Changes that cannot be made, and why.
#include <array>
#include <cstdio>
#include <vtr/audio_transition/processor.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;
using bank = audio::basic_cascade<audio::no_stage, double>;

int main() {
  const std::array full{audio::section_coefficients{1, 0, 0, 0, 0}};
  const std::array half{audio::section_coefficients{0.5, 0, 0, 0, 0}};
  bank one, two, three, unbound;
  std::array<std::array<audio::section_state, 1>, 3> states;
  std::array<std::array<double, 1>, 3> scratch;
  std::array<double, 1> from, to;
  change::processor<bank> player;
  if (!one.bind(full, 1, {states[0], scratch[0]}) || !two.bind(half, 1, {states[1], scratch[1]}) ||
      !three.bind(full, 1, {states[2], scratch[2]}) || !player.bind(one, 1, {from, to}))
    return 1;

  // guide: ask
  const auto ask = [&](const char* what, bank& target) {
    const auto answer = player.transition_to(target, {.fade_frames = 100});
    std::printf("%-22s %s\n", what,
                !answer                                   ? describe(answer.error())
                : *answer == change::admission::unchanged ? "sounds the same: nothing to do"
                                                          : "changing");
  };
  // guide: end
  ask("one without filters", unbound);
  ask("the same settings", three);
  ask("half as loud", two);
  ask("once more", three);
}
