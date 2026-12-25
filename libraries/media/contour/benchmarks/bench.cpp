// What Contour costs: the design of its filters, and the enhancer where a sound card calls,
// with a block of 1 ms (48 frames of stereo at 48 kHz), once with the knobs left alone and
// once with both turned before every block.
#include <array>
#include <cstdint>
#include <vtr/audio/chain.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/contour/model.hpp>

namespace {
using vtr::contour::enhancer;

// Two knobs that never stand still, over most of their ranges.
enhancer turned(std::uint64_t i) {
  return {.bass_db = -8 + 12 * static_cast<double>(i % 97) / 97,
          .treble_db = 1 + 5 * static_cast<double>(i % 89) / 89};
}
std::array<float, 96> noise() {
  std::array<float, 96> made;
  std::uint32_t state = 1;
  for (float& sample : made) {
    state = state * 1664525u + 1013904223u;
    sample = static_cast<float>(static_cast<std::int32_t>(state)) * 0x1p-32F;
  }
  return made;
}
template <bool Turn>
void one_millisecond(std::uint64_t n) {
  vtr::audio::chain sound{vtr::audio::stereo(48000), enhancer{}};
  const auto before = noise();
  for (std::uint64_t i = 0; i < n; ++i) {
    if constexpr (Turn)
      (void)sound.set(turned(i));
    auto block = before;
    sound.process(block);
    vtr::bench::do_not_optimize(block);
  }
}
} // namespace

BENCHMARK("contour: representative operation", n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::contour::prepare(48000, {static_cast<double>(i % 101) / 100, .5});
    vtr::bench::do_not_optimize(r);
  }
}
BENCHMARK("contour: both knobs turned", n) {
  vtr::audio::chain sound{vtr::audio::stereo(48000), enhancer{}};
  for (std::uint64_t i = 0; i < n; ++i) {
    auto taken = sound.set(turned(i));
    vtr::bench::do_not_optimize(taken);
  }
}
BENCHMARK("contour: 1 ms of stereo", n) { one_millisecond<false>(n); }
BENCHMARK("contour: 1 ms of stereo, both knobs turned", n) { one_millisecond<true>(n); }
VTR_BENCH_MAIN
