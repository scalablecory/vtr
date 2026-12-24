// Sample conversion between little-endian PCM or IEEE float byte blocks and float32
// samples, independent of any container (wav.hpp parses one).
//
// PCM n-bit values scale by 2^(n-1): the most negative code is -1.0 and the largest
// positive code is just below 1.0; 8-bit PCM is offset binary (unsigned). Encoding
// rounds to nearest, ties away from zero, and +1.0 becomes the largest positive code.
// Every block call is transactional: the whole block is checked (format, size, room,
// overlap, every sample) before any output byte is written. Bytes are read and written
// one at a time, never through an unaligned typed load. No dither, no normalization,
// no allocation; the input decoded here is untrusted (fuzzed).
#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/fmath/fmath.hpp>

namespace vtr::audio_sample {
// The sample encodings: unsigned 8-bit PCM, signed little-endian 16, 24 and 32-bit PCM,
// and little-endian IEEE binary32 and binary64.
enum class format { pcm_u8, pcm_s16, pcm_s24, pcm_s32, float32, float64 };
// `invalid_format` and `invalid_policy`: an enumerator outside its enum;
// `malformed_size`: input bytes not a whole number of samples; `short_output`: not
// enough room for every sample; `alias`: input and output overlap; `nonfinite`: a NaN or
// infinity; `out_of_range`: a decoded value beyond float32, or (encoding to PCM with
// `clipping::reject`) a sample outside [-1, 1].
enum class error {
  invalid_format,
  invalid_policy,
  malformed_size,
  short_output,
  alias,
  nonfinite,
  out_of_range
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::invalid_format:
    return "the program asked for a sample format that does not exist";
  case error::invalid_policy:
    return "the program did not say what to do with a sample that is too loud";
  case error::malformed_size:
    return "the sound ends inside a sample";
  case error::short_output:
    return "there is no room for every sample";
  case error::alias:
    return "the program would write over the samples that it reads";
  case error::nonfinite:
    return "a sample is infinite, or not a number";
  case error::out_of_range:
    return "a sample is too loud for this format";
  }
  return "unknown error";
}
// What encoding to PCM does with a sample outside [-1, 1]: refuse the block, or clamp.
enum class clipping { reject, hard };
// The bytes one sample of `f` takes; 0 for a value outside the enum.
constexpr std::size_t bytes_per_sample(format f) noexcept {
  switch (f) {
  case format::pcm_u8:
    return 1;
  case format::pcm_s16:
    return 2;
  case format::pcm_s24:
    return 3;
  case format::pcm_s32:
  case format::float32:
    return 4;
  case format::float64:
    return 8;
  }
  return 0;
}
// True when the byte ranges [a, a + an) and [b, b + bn) share a byte; empty ranges
// overlap nothing.
inline bool overlaps(const void* a, std::size_t an, const void* b, std::size_t bn) noexcept {
  if (!an || !bn)
    return false;
  const auto x = reinterpret_cast<std::uintptr_t>(a), y = reinterpret_cast<std::uintptr_t>(b);
  return x <= y ? y - x < an : x - y < bn;
}
// One sample of `f` at `p` (which must hold `bytes_per_sample(f)` bytes) as a double,
// unchecked: a float sample may be NaN, infinite or beyond float32. NaN for a format
// outside the enum.
inline double load(format f, const std::byte* p) noexcept {
  switch (f) {
  case format::pcm_u8:
    return (static_cast<int>(std::to_integer<unsigned>(p[0])) - 128) / 128.;
  case format::pcm_s16:
    return std::bit_cast<std::int16_t>(load_le16(p)) / 32768.;
  case format::pcm_s24: {
    const auto u = load_le16(p) | (std::to_integer<std::uint32_t>(p[2]) << 16);
    return static_cast<double>(static_cast<std::int64_t>(u) -
                               ((u & 0x800000u) ? 0x1000000LL : 0LL)) /
           8388608.;
  }
  case format::pcm_s32:
    return std::bit_cast<std::int32_t>(load_le32(p)) / 2147483648.;
  case format::float32:
    return std::bit_cast<float>(load_le32(p));
  case format::float64:
    return std::bit_cast<double>(load_le64(p));
  }
  return fmath::nan;
}
// A block is transactional: validate every sample before writing any output.
// Decodes all of `input` into the start of `output` and returns the sample count.
// Errors: `invalid_format`, `malformed_size`, `short_output`, `alias`, `nonfinite`,
// `out_of_range` (a float64 sample beyond float32).
inline std::expected<std::size_t, error> decode(format f, std::span<const std::byte> input,
                                                std::span<float> output) noexcept {
  const auto width = bytes_per_sample(f);
  if (!width)
    return std::unexpected(error::invalid_format);
  if (input.size() % width)
    return std::unexpected(error::malformed_size);
  const auto n = input.size() / width;
  if (output.size() < n)
    return std::unexpected(error::short_output);
  if (overlaps(input.data(), input.size(), output.data(), n * sizeof(float)))
    return std::unexpected(error::alias);
  for (std::size_t i = 0; i < n; ++i) {
    const auto x = load(f, input.data() + i * width);
    if (!fmath::isfinite(x))
      return std::unexpected(error::nonfinite);
    if (fmath::fabs(x) > std::numeric_limits<float>::max())
      return std::unexpected(error::out_of_range);
  }
  for (std::size_t i = 0; i < n; ++i)
    output[i] = static_cast<float>(load(f, input.data() + i * width));
  return n;
}
// Encodes all of `input` into the start of `output` and returns the bytes written,
// transactionally like `decode`. Float formats keep any finite value (above 1.0 and
// signed zero included); PCM formats take [-1, 1], or clamp to it under
// `clipping::hard`. Errors: `invalid_format`, `invalid_policy`, `short_output`,
// `alias`, `nonfinite`, `out_of_range`.
inline std::expected<std::size_t, error> encode(format f, std::span<const float> input,
                                                std::span<std::byte> output,
                                                clipping policy = clipping::reject) noexcept {
  const auto width = bytes_per_sample(f);
  if (!width)
    return std::unexpected(error::invalid_format);
  if (policy != clipping::reject && policy != clipping::hard)
    return std::unexpected(error::invalid_policy);
  if (input.size() > output.size() / width)
    return std::unexpected(error::short_output);
  const auto n = input.size();
  if (overlaps(input.data(), input.size_bytes(), output.data(), n * width))
    return std::unexpected(error::alias);
  const bool integer = f != format::float32 && f != format::float64;
  for (float x : input) {
    if (!fmath::isfinite(x))
      return std::unexpected(error::nonfinite);
    if (integer && policy == clipping::reject && (x < -1 || x > 1))
      return std::unexpected(error::out_of_range);
  }
  for (std::size_t i = 0; i < n; ++i) {
    auto* p = output.data() + i * width;
    if (f == format::float32) {
      store_le32(p, std::bit_cast<std::uint32_t>(input[i]));
      continue;
    }
    if (f == format::float64) {
      store_le64(p, std::bit_cast<std::uint64_t>(static_cast<double>(input[i])));
      continue;
    }
    double x = input[i];
    x = x < -1 ? -1 : x > 1 ? 1 : x;
    const auto bits = static_cast<unsigned>(width * 8);
    const auto scale = std::int64_t{1} << (bits - 1);
    const double scaled = x * static_cast<double>(scale);
    auto value = static_cast<std::int64_t>(scaled + (scaled < 0 ? -.5 : .5)); // nearest, ties away
    if (value >= scale)
      value = scale - 1;
    if (f == format::pcm_u8)
      value += 128;
    const auto encoded = static_cast<std::uint64_t>(value);
    for (std::size_t j = 0; j < width; ++j)
      p[j] = static_cast<std::byte>(encoded >> (8 * j));
  }
  return n * width;
}
} // namespace vtr::audio_sample
