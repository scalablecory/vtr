// Any two rates and any bits for samples, cut in any way: what comes out is finite, the same as
// from a second resampler that is given the signal in other pieces, and as many frames as
// `needed` and `length` say.
//
// The input: the two rates, the channels, the size of the pieces and of the room for them; then
// four bytes for each sample.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>

using namespace vtr::signal_resample;

namespace {
struct input {
  std::span<const std::uint8_t> left;
  std::uint8_t byte() noexcept {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  }
  // One of the usual rates by a byte, or the eight bytes of any `double`.
  double rate() noexcept {
    constexpr std::array<double, 10> usual{8000,  11025, 16000, 22050,  32000,
                                           44100, 48000, 96000, 192000, 47999.999};
    if (const auto which = byte(); which < 0xc0)
      return usual[which % usual.size()];
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i)
      bits = bits << 8 | byte();
    return std::bit_cast<double>(bits);
  }
};
void must(bool holds) noexcept {
  if (!holds)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  const double from = in.rate(), to = in.rate();
  const unsigned channels = in.byte() % 2u + 1u;
  const std::size_t piece = in.byte() + 1u, room = in.byte() + 1u;
  if (const auto no = refused(from, to)) {
    must(*describe(*no) != 0);
    return 0;
  }
  // So that no input takes long, whatever the ratio is.
  const std::size_t most = to > from ? static_cast<std::size_t>(4000 * from / to) + 1 : 4000;
  std::vector<float> samples(std::min(in.left.size() / 4 / channels, most) * channels);
  if (!samples.empty())
    std::memcpy(samples.data(), in.left.data(), samples.size() * sizeof(float));
  const std::size_t frames = samples.size() / channels;

  // One gives room for all of it at once.
  resampler<2> one(from, to, channels), two = one;
  const auto length = static_cast<std::size_t>(one.length(frames));
  std::vector<float> whole((length + 1) * channels), pieces;
  auto done = one.process(samples, whole);
  must(done.taken == frames);
  must(done.given == length || one.needed(1) > 0);
  done.given += one.end(std::span(whole).subspan(done.given * channels));
  must(done.given == length);
  must(one.end(std::span(whole).subspan(0, channels)) == 0);

  // The other is asked how much it needs for each block, and given no more than `piece`.
  std::vector<float> block(room * channels);
  for (std::span<const float> left(samples); !left.empty();) {
    const auto need = two.needed(room);
    const auto part = left.first(std::min(left.size(), piece * channels));
    const auto step = two.process(part, block);
    must(step.given <= room && step.taken <= part.size() / channels);
    must((step.given == room) == (part.size() / channels >= need));
    left = left.subspan(step.taken * channels);
    pieces.insert(pieces.end(), block.begin(),
                  block.begin() + static_cast<std::ptrdiff_t>(step.given * channels));
  }
  while (const auto given = two.end(block))
    pieces.insert(pieces.end(), block.begin(),
                  block.begin() + static_cast<std::ptrdiff_t>(given * channels));
  must(pieces.size() == length * channels);
  must(pieces.empty() ||
       std::memcmp(pieces.data(), whole.data(), pieces.size() * sizeof(float)) == 0);
  must(one.replaced() == two.replaced());
  for (const float sample : pieces)
    must(vtr::fmath::isfinite(static_cast<double>(sample)));
  return 0;
}
