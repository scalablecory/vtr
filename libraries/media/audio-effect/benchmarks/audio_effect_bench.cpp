// What an effect costs the audio thread beyond its chain: a block of 10 ms, 480 frames of
// stereo at 48 kHz, by the chain alone and by `running`; one that another thread has turned a
// knob for; and silence. And what a turn costs the thread that turns.
#include <array>
#include <cstdint>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/bench/bench.hpp>

namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
using namespace vtr::audio::literals;

namespace {
struct tint {
  static constexpr fx::about about{
      .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", .name = "Tint", .maker = "Benchmark"};
  double louder = 6;
  static constexpr auto knobs = fx::knobs(&tint::louder, "louder", -12, 12);
  auto effects() const {
    return std::tuple{audio::high_pass(80_Hz), audio::gain(audio::decibels(louder))};
  }
};
using block = std::array<float, 960>;
block noise() {
  block made;
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-32F;
  }
  return made;
}
} // namespace

BENCHMARK("audio effect: 10 ms of stereo, the chain alone", n) {
  audio::chain itself{audio::stereo(48000), audio::high_pass(80_Hz), audio::gain(6_dB)};
  const block sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    itself.process(out);
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio effect: 10 ms of stereo, an effect", n) {
  fx::running<tint> effect({48000, 2});
  const block sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    effect.process(out);
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio effect: 10 ms of silence, an effect", n) {
  fx::running<tint> effect({48000, 2});
  block out = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(effect.process(out, true));
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio effect: a turn of a knob, and the block after it", n) {
  fx::running<tint> effect({48000, 2});
  const block sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(effect.turn({.knobs = {.louder = i % 2 == 0 ? 3.0 : 6.0}}));
    block out = sound;
    effect.process(out);
    vtr::bench::do_not_optimize(out);
  }
}
VTR_BENCH_MAIN
