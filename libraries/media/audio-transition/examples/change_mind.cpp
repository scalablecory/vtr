// Changes its mind in the middle of a fade, and goes back from where it is.
#include <array>
#include <cstdio>
#include <vtr/audio_transition/processor.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;
using bank = audio::basic_cascade<audio::no_stage, double>;

int main() {
  // Two effects that are easy to tell apart: one leaves the sound alone, one is silent.
  const std::array full{audio::section_coefficients{1, 0, 0, 0, 0}};
  const std::array none{audio::section_coefficients{0, 0, 0, 0, 0}};
  bank sound, silence;
  std::array<audio::section_state, 1> state, other_state;
  std::array<double, 1> scratch, other_scratch, from, to;
  change::processor<bank> player;
  if (!sound.bind(full, 1, {state, scratch}) ||
      !silence.bind(none, 1, {other_state, other_scratch}) || !player.bind(sound, 1, {from, to}))
    return 1;

  const char* gap = ""; // before a sample: none before the first
  const auto play = [&](int samples) {
    std::array<float, 32> block;
    block.fill(1);
    const auto part = std::span(block).first(samples);
    if (player.process(part, part).why == audio::reason::failed)
      return false;
    for (const float sample : part) {
      std::printf("%s%.1f", gap, sample);
      gap = " ";
    }
    return true;
  };
  // guide: cancel
  if (!player.transition_to(silence, {.fade_frames = 11}) || !play(6)) // half of the fade
    return 1;
  if (!player.cancel(6) || !play(8)) // and back, in 6 frames
    return 1;
  // guide: end
  std::puts(player.active_bank() == &sound ? "\nthe sound is back" : "\nit is not");
}
