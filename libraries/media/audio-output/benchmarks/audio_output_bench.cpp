#include <array>
#include <chrono>
#include <cstdio>
#include <vtr/audio_output/testing/simulated_output.hpp>

void fill(void*, std::span<float> block) noexcept {
  for (float& sample : block)
    sample = 0.125F;
}

int main() {
  vtr::audio_output::testing::simulated_output endpoint;
  if (!endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 256}))
    return 1;
  endpoint.start({.context = nullptr, .render = fill});
  std::array<float, 512> block{};
  const auto began = std::chrono::steady_clock::now();
  for (int i = 0; i < 100'000; ++i)
    endpoint.render(block);
  const auto elapsed = std::chrono::steady_clock::now() - began;
  (void)endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("100000 callback blocks in %lld ns\n",
              static_cast<long long>(
                  std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()));
}
