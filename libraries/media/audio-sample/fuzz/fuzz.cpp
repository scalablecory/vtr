#include <array>
#include <vtr/audio_sample/convert.hpp>
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!size || size > 4096)
    return 0;
  using namespace vtr::audio_sample;
  const auto f = static_cast<format>(data[0] % 6);
  const auto width = bytes_per_sample(f);
  auto bytes = std::as_bytes(std::span(data + 1, ((size - 1) / width) * width));
  std::array<float, 4096> samples{};
  std::array<std::byte, 32768> encoded{};
  auto n = decode(f, bytes, samples);
  if (n)
    (void)encode(f, std::span(samples).first(*n), encoded, clipping::hard);
  return 0;
}
