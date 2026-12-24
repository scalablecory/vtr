// Sound that arrives in blocks of one size and leaves in blocks of another, in stereo.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vector>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/filter_design/design.hpp>

namespace audio = vtr::audio_process;

constexpr std::size_t channels = 2;

int main() {
  // Less rumble, more air; the channels share the filters and have a state each.
  const auto low = vtr::filter_design::peaking(48000, 60, 0.7, -12),
             high = vtr::filter_design::peaking(48000, 9000, 0.7, 4);
  if (!low || !high)
    return 1;
  const std::array sections{*low, *high};
  audio::cascade effect;
  std::array<audio::section_state, sections.size() * channels> states;
  std::array<double, channels> scratch;
  if (!effect.bind(sections, channels, {states, scratch}))
    return 1;

  int sent = 0;
  double sum = 0;
  const auto send = [&](std::span<const float> packet) { // stands for the sound card
    ++sent;
    for (const float sample : packet)
      sum += double(sample) * sample;
  };

  // guide: loop
  std::array<float, 480 * channels> packet; // the sound card takes 480 frames at a time
  std::size_t filled = 0;                   // samples of it
  for (int block = 0; block < 100; ++block) {
    std::array<float, 1000 * channels> arrived; // the microphone gives 1000
    for (std::size_t i = 0; i < arrived.size(); ++i)
      arrived[i] = float(0.5 * std::sin(0.05 * double(block * 1000 + i / channels)));

    for (std::span<const float> input = arrived; !input.empty();) {
      const auto done = effect.process(input, std::span(packet).subspan(filled));
      if (done.why == audio::reason::failed)
        return 1;
      input = input.subspan(done.consumed * channels);
      filled += done.produced * channels;
      if (filled == packet.size()) {
        send(packet);
        filled = 0;
      }
    }
  }
  // guide: end
  std::printf("%d packets sent, %zu frames wait for the next\n", sent, filled / channels);
  return sum > 0 ? 0 : 1;
}
