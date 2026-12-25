// What the object around an effect costs: a block of 10 ms, 480 frames of stereo at 48 kHz, by
// the chain alone and through the object as the engine calls it; a format that is locked and
// unlocked, which takes and locks the memory; and a knob, from the store to the audio thread.
#include <array>
#include <cstdint>
#include <span>
#include <tuple>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/audio_effect/settings.hpp>
#include <vtr/audio_effect/testing/engine.hpp>
#include <vtr/bench/bench.hpp>

namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;
using namespace vtr::audio::literals;

struct tint {
  static constexpr fx::about about{
      .id = "c2b7f8a4-3e1d-4f60-9a75-1d8e6b0c5f29", .name = "Tint", .maker = "Benchmark"};
  double louder = 6;
  static constexpr auto knobs = fx::knobs(&tint::louder, "louder", -12, 12);
  auto effects() const {
    return std::tuple{audio::high_pass(80_Hz), audio::gain(audio::decibels(louder))};
  }
};
VTR_AUDIO_EFFECT(tint)

namespace {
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

BENCHMARK("audio effect on Windows: 10 ms of stereo, the chain alone", n) {
  audio::chain itself{audio::stereo(48000), audio::high_pass(80_Hz), audio::gain(6_dB)};
  const block sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    itself.process(out);
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio effect on Windows: 10 ms of stereo, through the object", n) {
  fx::testing::engine engine;
  engine.watch(false);
  engine.start({.rate = 48000, .channels = 2});
  const block sound = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    block out = sound;
    engine.process(out);
    vtr::bench::do_not_optimize(out);
  }
}
BENCHMARK("audio effect on Windows: a format locked and unlocked", n) {
  fx::testing::engine engine;
  for (std::uint64_t i = 0; i < n; ++i)
    engine.start({.rate = 48000, .channels = 2}); // which stops the one before
}
BENCHMARK("audio effect on Windows: a knob saved, read again and told", n) {
  fx::testing::engine engine;
  engine.start({.rate = 48000, .channels = 2});
  fx::settings<tint> settings(engine.store());
  for (std::uint64_t i = 0; i < n; ++i)
    settings.save({.louder = i % 2 == 0 ? 3.0 : 6.0});
}
VTR_BENCH_MAIN
