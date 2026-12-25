// Samples out of bytes that arrive in pieces of any size, from a pipe or a network: the
// part of a sample at the end of a piece is kept until the rest of it comes (decision 0247
// item 7). A sample that is no number is silence, and one beyond `float` the largest there
// is; both are counted, and the sound goes on. The input is untrusted (fuzzed).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/audio_sample/convert.hpp>

namespace vtr::audio_sample {
// One stream of bytes in one format. Copying it copies the part of a sample that it keeps.
class decoder {
public:
  explicit constexpr decoder(format encoding) noexcept : encoding_(encoding) {}

  // How many samples `feed` gives for `bytes` more bytes.
  [[nodiscard]] constexpr std::size_t samples_of(std::size_t bytes) const noexcept {
    const auto width = bytes_per_sample(encoding_);
    return width == 0 ? 0 : (bytes / width) + ((bytes % width) + have_) / width;
  }

  // Takes all of `bytes` and returns the samples that are complete now, the start of
  // `room`. Errors, with nothing taken: `invalid_format`, `short_output` when `room` holds
  // fewer than `samples_of(bytes.size())`, `alias` when the two overlap. Allocates nothing.
  [[nodiscard]] std::expected<std::span<float>, error> feed(std::span<const std::byte> bytes,
                                                            std::span<float> room) noexcept {
    const auto width = bytes_per_sample(encoding_);
    if (width == 0)
      return std::unexpected(error::invalid_format);
    const auto count = samples_of(bytes.size());
    if (room.size() < count)
      return std::unexpected(error::short_output);
    if (overlaps(bytes.data(), bytes.size(), room.data(), count * sizeof(float)))
      return std::unexpected(error::alias);
    std::size_t done = 0;
    if (have_ > 0) {
      const auto more = std::min(width - have_, bytes.size());
      std::copy_n(bytes.begin(), more, part_.begin() + static_cast<std::ptrdiff_t>(have_));
      have_ += more;
      bytes = bytes.subspan(more);
      if (have_ == width) {
        room[done++] = take(part_.data());
        have_ = 0;
      }
    }
    for (; bytes.size() >= width; bytes = bytes.subspan(width))
      room[done++] = take(bytes.data());
    if (!bytes.empty()) {
      std::copy(bytes.begin(), bytes.end(), part_.begin());
      have_ = bytes.size();
    }
    return room.first(done);
  }

  // The bytes of a sample that has not ended yet; not 0 at the end of the sound means that
  // it was cut off.
  [[nodiscard]] constexpr std::size_t pending() const noexcept { return have_; }
  // Samples so far that were no numbers, or beyond `float`.
  [[nodiscard]] constexpr std::uint64_t replaced() const noexcept { return replaced_; }

private:
  float take(const std::byte* from) noexcept {
    const double value = load(encoding_, from);
    constexpr double most = std::numeric_limits<float>::max();
    if (fmath::fabs(value) <= most)
      return static_cast<float>(value);
    ++replaced_;
    return !fmath::isfinite(value) ? 0.F : static_cast<float>(value < 0 ? -most : most);
  }

  format encoding_;
  std::array<std::byte, 8> part_{}; // the sample that is not complete
  std::size_t have_ = 0;            // bytes of it
  std::uint64_t replaced_ = 0;
};
} // namespace vtr::audio_sample
