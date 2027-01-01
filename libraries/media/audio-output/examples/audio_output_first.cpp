#include <array>
#include <cstdio>
#include <vtr/audio_output/testing/simulated_output.hpp>

void silence(void*, std::span<float> samples) noexcept {
  for (float& sample : samples)
    sample = 0.0F;
}

int main() {
  // guide: backend
  vtr::audio_output::testing::simulated_output endpoint;
  // guide: end
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 128});
  if (!opened)
    return 1;
  endpoint.start({.context = nullptr, .render = silence});
  std::array<float, 64> block{};
  endpoint.render(block);
  const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("%u Hz, %u channels, %llu frames, stop %u\n", opened->sample_rate, opened->channels,
              static_cast<unsigned long long>(endpoint.stats().frames_rendered),
              static_cast<unsigned>(stopped));
}
