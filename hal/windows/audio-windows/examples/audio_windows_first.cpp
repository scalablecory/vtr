#include <chrono>
#include <iostream>
#include <thread>
#include <vtr/audio_output/windows.hpp>

namespace {
void silence(void*, std::span<float> samples) noexcept {
  for (float& sample : samples)
    sample = 0.0F;
}
} // namespace

int main() {
  vtr::audio_output::windows::output endpoint;
  auto opened = endpoint.open({48'000, 2, 480});
  if (!opened) {
    std::cout << (opened.error() == vtr::audio_output::open_outcome::no_device
                      ? "no render device\n"
                      : "unsupported endpoint mix format\n");
    return 0;
  }
  endpoint.start({nullptr, silence});
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const auto result =
      endpoint.stop(vtr::audio_output::stop_mode::drain, vtr::time::milliseconds(500));
  std::cout << "rendered " << endpoint.stats().frames_rendered << " frames; stop result "
            << static_cast<unsigned>(result) << '\n';
}
