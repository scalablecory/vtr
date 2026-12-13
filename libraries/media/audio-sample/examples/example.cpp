#include <array>
#include <vtr/audio_sample/convert.hpp>
int main() {
  std::array<std::byte, 2> bytes{std::byte{0}, std::byte{64}};
  std::array<float, 1> x{};
  return vtr::audio_sample::decode(vtr::audio_sample::format::pcm_s16, bytes, x) && x[0] == .5f ? 0
                                                                                                : 1;
}
