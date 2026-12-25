// Sound into bytes with dither: a little noise before the rounding to 8 or 16 bits, so that
// what is lost becomes an even hiss and not a distortion that follows the music (decision
// 0247 item 7).
//
// The noise has a triangular distribution of two steps in all, the sum of two even ones,
// which makes the mean and the power of the error the same for every sound. It begins with
// the first sample that does not fit the format, and stays on: a file of 16 bits that
// nobody has changed gets the same bits again. It has a fixed start, so the same sound gives
// the same bytes. It is no source of chance for anything else.
#pragma once
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio_sample/convert.hpp>

namespace vtr::audio_sample {
// What `encode` did with a block.
struct encoded {
  std::size_t bytes;      // written
  std::uint64_t clipped;  // samples that were too loud, and are at full scale now
  std::uint64_t replaced; // samples that were no numbers, and are silence now
};

// The noise of one sound, from its first block to its last.
class dither {
public:
  // One value of the noise, between -1 and 1 step of the format.
  constexpr double next() noexcept {
    // A linear congruential step modulo 2^64, whose upper bits are the good ones, and a
    // mix of them; two halves give the two even distributions.
    state_ = state_ * 0xD1342543DE82EF95U + 0x9E3779B97F4A7C15U;
    std::uint64_t bits = state_ ^ (state_ >> 32);
    bits *= 0xDABA0B6EB09322E3U;
    bits ^= bits >> 32;
    const auto first = static_cast<double>(bits >> 32), second = static_cast<double>(bits & ~0U);
    return (first - second) * 0x1p-32;
  }
  // Whether a sample has been rounded already.
  [[nodiscard]] constexpr bool started() const noexcept { return started_; }

private:
  friend std::expected<encoded, error> encode(format, std::span<const float>, std::span<std::byte>,
                                              dither&) noexcept;
  std::uint64_t state_ = 0; // of the generator
  bool started_ = false;    // set by the first sample that does not fit, for good
};

// Writes all of `input` to the start of `output` in the format `encoding`, with `noise` for
// 8 and 16 bits. No sample is refused. Errors, with nothing written and no noise used:
// `invalid_format`, `short_output`, `alias`. Allocates nothing.
[[nodiscard]] inline std::expected<encoded, error> encode(format encoding,
                                                          std::span<const float> input,
                                                          std::span<std::byte> output,
                                                          dither& noise) noexcept {
  const auto width = bytes_per_sample(encoding);
  if (width == 0)
    return std::unexpected(error::invalid_format);
  if (input.size() > output.size() / width)
    return std::unexpected(error::short_output);
  if (overlaps(input.data(), input.size_bytes(), output.data(), input.size() * width))
    return std::unexpected(error::alias);
  encoded done{.bytes = input.size() * width, .clipped = 0, .replaced = 0};
  const bool whole = encoding != format::float32 && encoding != format::float64;
  const bool noisy = encoding == format::pcm_u8 || encoding == format::pcm_s16;
  const std::int64_t scale = whole ? std::int64_t{1} << (width * 8 - 1) : 1;
  for (const float sample : input) {
    double value = static_cast<double>(sample);
    if (!fmath::isfinite(value)) {
      ++done.replaced;
      value = 0;
    }
    std::byte* to = output.data();
    output = output.subspan(width);
    if (encoding == format::float32) {
      store_le32(to, std::bit_cast<std::uint32_t>(static_cast<float>(value)));
      continue;
    }
    if (encoding == format::float64) {
      store_le64(to, std::bit_cast<std::uint64_t>(value));
      continue;
    }
    if (value < -1 || value > 1) {
      ++done.clipped;
      value = value < 0 ? -1 : 1;
    }
    value *= static_cast<double>(scale);
    if (noisy) {
      noise.started_ = noise.started_ || value == static_cast<double>(scale) ||
                       value != static_cast<double>(static_cast<int>(value));
      if (noise.started_)
        value += noise.next();
    }
    // To the nearest, ties away from zero, as the other `encode` does.
    auto step = static_cast<std::int64_t>(value + (value < 0 ? -.5 : .5));
    step = step >= scale ? scale - 1 : step < -scale ? -scale : step;
    if (encoding == format::pcm_u8)
      step += 128;
    for (std::size_t i = 0; i < width; ++i)
      to[i] = static_cast<std::byte>(static_cast<std::uint64_t>(step) >> (8 * i));
  }
  return done;
}
} // namespace vtr::audio_sample
