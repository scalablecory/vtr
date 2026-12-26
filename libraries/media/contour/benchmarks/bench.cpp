// What Contour costs: the design of its filters, and the enhancer where a sound card calls,
// with a block of 1 ms (48 frames of stereo at 48 kHz), once with the knobs left alone and
// once with both turned before every block.
#include <array>
#include <cstdint>
#include <vtr/audio/chain.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/contour/enhancer.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/contour/moving.hpp>

namespace {
using vtr::contour::enhancer;

// Two knobs that never stand still, over all of their ranges.
enhancer turned(std::uint64_t i) {
  return {.bass = static_cast<double>(i % 97) / 96, .treble = static_cast<double>(i % 89) / 88};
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
// The knob that moves by itself, on a deep note that comes and goes four times a second, so that
// it is on its way for most of the time.
template <class Effect>
void movement(std::uint64_t n, const Effect& how) {
  static const auto song = [] {
    std::array<float, 24000> made; // 250 ms of stereo
    for (std::size_t i = 0; i < made.size(); ++i) {
      const double at = static_cast<double>(i / 2) / 48000;
      made[i] = static_cast<float>(0.5 * vtr::fmath::exp(-at / 0.1) *
                                   vtr::fmath::sin(2 * vtr::fmath::pi * 55 * at));
    }
    return made;
  }();
  vtr::audio::chain sound{vtr::audio::stereo(48000), how};
  std::array<float, 96> block;
  for (std::uint64_t i = 0; i < n; ++i) {
    __builtin_memcpy(block.data(), song.data() + i % 250 * block.size(), sizeof(block));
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
BENCHMARK("contour: 1 ms of a drum, orange", n) { movement(n, vtr::contour::orange); }
BENCHMARK("contour: 1 ms of a drum, moving with a movement of 0", n) {
  movement(n, vtr::contour::moving{.bass = 0.8});
}
BENCHMARK("contour: 1 ms of a drum, moving with a movement of 1", n) {
  movement(n, vtr::contour::moving{.bass = 0.8, .movement = 1});
}
VTR_BENCH_MAIN
