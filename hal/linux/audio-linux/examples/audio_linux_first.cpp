#include <vtr/audio_linux/output.hpp>

#include <algorithm>
#include <cstdio>

void silence(void*, std::span<float> block) noexcept { std::ranges::fill(block, 0.0F); }

int main() {
  // guide: start
  vtr::audio_linux::output endpoint;
  const auto opened =
      endpoint.open({.sample_rate = 48'000, .channels = 2, .preferred_frames_per_callback = 480});
  if (!opened) {
    std::puts(opened.error() == vtr::audio_output::open_outcome::no_device ? "no device"
                                                                           : "unsupported format");
    return 0;
  }
  endpoint.start({.context = nullptr, .render = silence});
  const auto stopped = endpoint.stop(vtr::audio_output::stop_mode::discard, vtr::time::seconds(1));
  std::printf("opened %u Hz, %u channels; stop %u\n", opened->sample_rate, opened->channels,
              static_cast<unsigned>(stopped));
  // guide: end
}
