// What Contour costs the thread that plays, for 10 ms of stereo at a time, which is what Windows
// gives it: at 48 and 192 kHz, still and moving, beside the same effect without a third knob.
#include "contour_effect.hpp"

#include <cstdint>
#include <span>
#include <vector>
#include <vtr/audio_effect/running.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/fmath/fmath.hpp>

namespace {
// Contour as it is without movement: the gain and the enhancer.
struct two_knobs {
  static constexpr vtr::audio_effect::about about = contour_effect::about;
  double bass = 0.6;
  static constexpr auto knobs = vtr::audio_effect::knobs(&two_knobs::bass, "bass", 0, 1);
  auto effects() const {
    const vtr::contour::enhancer how{.bass = bass};
    return std::tuple{vtr::audio::gain(-vtr::contour::room(how)), how};
  }
};

// A deep note that is struck every quarter of a second, so that the bass is on its way for most
// of the time; and then, if it is to be, as much of nothing.
std::vector<float> song(double rate, double seconds_of_silence) {
  std::vector<float> made;
  for (std::size_t frame = 0; frame < static_cast<std::size_t>(rate / 4); ++frame) {
    const double at = static_cast<double>(frame) / rate;
    const double wave =
        0.5 * vtr::fmath::exp(-at / 0.1) * vtr::fmath::sin(2 * vtr::fmath::pi * 55 * at);
    made.insert(made.end(), 2, static_cast<float>(wave));
  }
  made.resize(made.size() + 2 * static_cast<std::size_t>(rate * seconds_of_silence));
  return made;
}

template <class Effect>
void ten_ms(std::uint64_t n, double rate, const Effect& knobs, double silence = 0) {
  vtr::audio_effect::running<Effect> plays({rate, 2}, {.knobs = knobs});
  const auto sound = song(rate, silence);
  const auto block = static_cast<std::size_t>(rate / 100) * 2;
  std::vector<float> out(block);
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::size_t at = i % (sound.size() / block) * block;
    __builtin_memcpy(out.data(), sound.data() + at, block * sizeof(float));
    plays.process(out);
    vtr::bench::do_not_optimize(out.data()[0]);
  }
}
} // namespace

BENCHMARK("contour effect: 10 ms at 48 kHz, without the third knob", n) {
  ten_ms(n, 48000, two_knobs{});
}
BENCHMARK("contour effect: 10 ms at 48 kHz, still", n) { ten_ms(n, 48000, contour_effect{}); }
BENCHMARK("contour effect: 10 ms at 48 kHz, still and loud", n) {
  ten_ms(n, 48000, contour_effect{.loud = true});
}
BENCHMARK("contour effect: 10 ms at 48 kHz, movement 1", n) {
  ten_ms(n, 48000, contour_effect{.movement = 1});
}
BENCHMARK("contour effect: 10 ms at 48 kHz, movement 1, a beat and 20 s of silence", n) {
  ten_ms(n, 48000, contour_effect{.movement = 1}, 20);
}
BENCHMARK("contour effect: 10 ms at 192 kHz, without the third knob", n) {
  ten_ms(n, 192000, two_knobs{});
}
BENCHMARK("contour effect: 10 ms at 192 kHz, still", n) { ten_ms(n, 192000, contour_effect{}); }
BENCHMARK("contour effect: 10 ms at 192 kHz, still and loud", n) {
  ten_ms(n, 192000, contour_effect{.loud = true});
}
BENCHMARK("contour effect: 10 ms at 192 kHz, movement 1", n) {
  ten_ms(n, 192000, contour_effect{.movement = 1});
}
BENCHMARK("contour effect: 10 ms at 192 kHz, movement 1, a beat and 20 s of silence", n) {
  ten_ms(n, 192000, contour_effect{.movement = 1}, 20);
}
VTR_BENCH_MAIN
