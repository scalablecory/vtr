// A player with four sounds and two effects to play them with: the one that is not heard is
// set up for the next.
#include <array>
#include <cmath>
#include <cstdio>
#include <expected>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/filter_design/design.hpp>

namespace audio = vtr::audio_process;
namespace change = vtr::audio_transition;

// guide: player
class player {
  using bank = audio::basic_cascade<audio::no_stage, double>;
  struct slot {
    bank effect;
    std::array<audio::section_coefficients, 1> filter;
    std::array<audio::section_state, 1> state;
    std::array<double, 1> scratch;
  };
  std::array<slot, 2> slots;
  std::array<double, 1> from, to;
  change::processor<bank> sound;

public:
  // Goes to another sound: false while a change is still under way, and for a filter that
  // cannot be used.
  bool choose(const audio::section_coefficients& filter) {
    if (sound.target_bank())
      return false;
    slot& next = sound.active_bank() == &slots[0].effect ? slots[1] : slots[0];
    next.effect.unbind();
    next.filter = {filter};
    if (!next.effect.bind(next.filter, 1, {next.state, next.scratch}))
      return false;
    if (!sound.active_bank())
      return sound.bind(next.effect, 1, {from, to}).has_value();
    return sound.transition_to(next.effect, {.fade_frames = 480, .warmup_frames = 480})
        .has_value();
  }
  bool play(std::span<float> block) {
    return sound.process(block, block).why != audio::reason::failed;
  }
};
// guide: end

int main() {
  const int rate = 48000;
  const struct {
    const char* name;
    double hz, db;
  } sounds[]{{"flat", 1000, 0}, {"warm", 200, 6}, {"voice", 2500, 8}, {"soft", 6000, -12}};

  player radio;
  std::array<float, 480> block; // a hundredth of a second
  int next = 0, waited = 0;
  for (int count = 0; count < 100; ++count) {
    if (next < 4 && count >= 1 + next) { // four presses, a hundredth of a second apart
      const auto filter =
          vtr::filter_design::peaking(rate, sounds[next].hz, 0.7, sounds[next].db);
      if (filter && radio.choose(*filter))
        std::printf("block %d: %s\n", count, sounds[next++].name);
      else
        ++waited;
    }
    for (int i = 0; i < std::ssize(block); ++i)
      block[i] = float(0.3 * std::sin(0.03 * (count * 480 + i)));
    if (count > 0 && !radio.play(block))
      return 1;
  }
  std::printf("%d times it was too early\n", waited);
}
