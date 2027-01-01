#include <vtr/audio_linux/output.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

void silence(void*, std::span<float> block) noexcept { std::ranges::fill(block, 0.0F); }

int main() {
  vtr::audio_linux::output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
  if (!opened) {
    std::puts("default ALSA endpoint unavailable");
    return 0;
  }
  endpoint.start({.context = nullptr, .render = silence});
  std::this_thread::sleep_for(std::chrono::seconds(1));
  const auto snapshot = endpoint.stats();
  (void)endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("%llu callback blocks, %llu frames\n",
              static_cast<unsigned long long>(snapshot.callback_calls),
              static_cast<unsigned long long>(snapshot.frames_rendered));
}
