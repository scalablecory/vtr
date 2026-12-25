// What a chain must not compile, each with a sentence that says why: `VTR_CASE` chooses. Case 0
// is what it takes, and compiles. CMakeLists.txt has the words that each other case must show.
#include <array>
#include <vtr/audio/chain.hpp>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/rate.hpp>
#include <vtr/audio_sample/sound.hpp>

using namespace vtr::audio;
using namespace vtr::audio::literals;

void check(std::array<float, 2>& block) {
  chain plain{stereo(48000), gain(1_dB), limiter{}};
  chain ducks{stereo(48000), duck{}};
  chain moves{stereo(48000), gain(1_dB), to_rate(16_kHz)};
#if VTR_CASE == 0
  plain.process(block);
  plain.set_strength(0.5);
  ducks.process(block, block);
  (void)moves.process(block, block);
  (void)moves.set<0>(gain(2_dB));
#elif VTR_CASE == 1
  ducks.process(block);
#elif VTR_CASE == 2
  plain.process(block, block);
#elif VTR_CASE == 3
  moves.process(block);
#elif VTR_CASE == 4
  moves.set_strength(0.5);
#elif VTR_CASE == 5
  (void)moves.set<1>(to_rate(8_kHz));
#elif VTR_CASE == 6
  chain twice{stereo(48000), to_rate(16_kHz), to_rate(8_kHz)};
#elif VTR_CASE == 7
  chain both{stereo(48000), duck{}, to_rate(16_kHz)};
#elif VTR_CASE == 8
  struct : vtr::audio_sample::form {
    std::array<float, 2> samples{};
    vtr::audio_sample::form form() const { return *this; }
  } fixed;
  (void)apply(fixed, to_rate(16_kHz));
#endif
}
