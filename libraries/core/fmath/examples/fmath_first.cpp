// A lamp that fades evenly. To the eye, half as bright is about a fifth of the light, so a
// dimmer looks up how long to switch its LED on: 4096 steps for 256 positions of a knob.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/fmath/fmath.hpp>

constexpr std::array<std::uint16_t, 256> make_steps() {
  std::array<std::uint16_t, 256> steps{};
  for (unsigned knob = 0; knob < steps.size(); ++knob)
    steps[knob] = static_cast<std::uint16_t>(vtr::fmath::pow(knob / 255.0, 2.2) * 4095 + 0.5);
  return steps;
}

constexpr auto steps = make_steps(); // by the compiler: the program holds only the table

int main() {
  for (const unsigned knob : {0u, 32u, 64u, 96u, 128u, 160u, 192u, 224u, 255u})
    std::printf("knob %3u: on for %4u of 4096 |%.*s\n", knob, unsigned{steps[knob]},
                steps[knob] / 128, "################################");
}
