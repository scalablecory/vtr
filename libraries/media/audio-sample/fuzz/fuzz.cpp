// Bytes of any content, in any format, to samples and back: at once, and in pieces.
#include <array>
#include <cmath>
#include <vector>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>

namespace {
void must(bool held) {
  if (!held)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (!size || size > 4096)
    return 0;
  using namespace vtr::audio_sample;
  const auto f = static_cast<format>(data[0] % 6);
  const auto width = bytes_per_sample(f);
  const auto all = std::as_bytes(std::span(data + 1, size - 1));
  const auto bytes = all.first(all.size() / width * width);
  std::array<float, 4096> samples{};
  std::array<std::byte, 32768> encoded{};
  const auto n = decode(f, bytes, samples);
  if (n)
    (void)encode(f, std::span(samples).first(*n), encoded, clipping::hard);

  // The same bytes in pieces that the input chooses, each with exactly the room it needs.
  decoder pieces(f);
  std::vector<float> sound;
  for (auto left = all; !left.empty();) {
    const auto piece = std::min<std::size_t>(1 + (data[0] / 6), left.size());
    std::vector<float> room(pieces.samples_of(piece));
    const auto got = pieces.feed(left.first(piece), room);
    must(got && got->size() == room.size());
    sound.insert(sound.end(), got->begin(), got->end());
    left = left.subspan(piece);
  }
  must(sound.size() == bytes.size() / width && pieces.pending() == all.size() % width);
  for (const float sample : sound)
    must(std::isfinite(sample));
  must(n.has_value() == (pieces.replaced() == 0));
  if (n)
    must(std::equal(sound.begin(), sound.end(), samples.begin()));

  dither noise;
  std::vector<std::byte> out(sound.size() * width);
  const auto done = encode(f, sound, out, noise);
  must(done && done->bytes == out.size() && done->replaced == 0);
  return 0;
}
