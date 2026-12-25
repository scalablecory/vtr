// An effect that calls Windows for each sample, which the test's engine must notice
// (vtr/audio_effect/testing/engine.hpp). Its first block goes well, with the watch off.
#include <cstdio>
#include <vector>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/audio_effect/testing/engine.hpp>

extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64(); // of Windows

struct rude {
  static constexpr vtr::audio_effect::about about{
      .id = "7a1f0c52-9d0b-4c55-8f63-2a9e5d1b7c40", .name = "Rude", .maker = "Tests"};
  auto effects() const {
    return std::tuple{[](double x) noexcept { return GetTickCount64() != 0 ? x : 0; }};
  }
};
VTR_AUDIO_EFFECT(rude)

int main() {
  vtr::audio_effect::testing::engine engine;
  engine.start({.rate = 48000, .channels = 2});
  std::vector<float> block(960, 0.5F);
  engine.watch(false);
  engine.process(block);
  std::printf("unwatched it plays\n");
  engine.watch(true);
  engine.process(block);
  std::printf("nobody noticed\n");
}
