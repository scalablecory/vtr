// An effect that breaks in the middle of a sound, and how it goes on.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_process/cascade.hpp>

namespace audio = vtr::audio_process;

int main() {
  const std::array half{audio::section_coefficients{0.5, 0, 0, 0, 0}};
  std::array<audio::section_state, 1> states;
  std::array<double, 1> scratch;
  audio::cascade effect;
  if (!effect.bind(half, 1, {states, scratch}))
    return 1;

  // guide: block
  std::array<float, 6> block{0.1f, 0.2f, 0.3f, NAN, 0.5f, 0.6f};
  std::span<float> left = block;
  while (!left.empty()) {
    const auto done = effect.process(left, left);
    left = left.subspan(done.produced);
    if (done.why == audio::reason::failed) {
      std::printf("after %zu samples: %s\n", done.produced, describe(done.detail.code));
      left[0] = 0; // silence for the bad one
      left = left.subspan(1);
      effect.reset(); // forgets the failure, and the sound before it
    }
  }
  // guide: end
  for (const float& sample : block)
    std::printf("%.2f%c", sample, &sample == &block.back() ? '\n' : ' ');
}
