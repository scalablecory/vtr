#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/core/endian.hpp>

namespace vtr::wav {
using audio_sample::format;
enum class error {
  signature,
  truncated,
  chunk_bounds,
  missing_format,
  duplicate_format,
  unsupported,
  malformed_format,
  malformed_data,
  size_overflow,
  short_output
};
struct description {
  format encoding = format::pcm_s16;
  std::uint16_t channels = 0;
  std::uint32_t sample_rate = 0;
  std::uint32_t channel_mask = 0; // zero means unspecified
  std::size_t frame_bytes() const noexcept {
    return channels * audio_sample::bytes_per_sample(encoding);
  }
};
inline bool id(const std::byte* p, const char* s) noexcept {
  for (unsigned i = 0; i < 4; ++i)
    if (p[i] != static_cast<std::byte>(s[i]))
      return false;
  return true;
}
inline void put_id(std::byte* p, const char* s) noexcept {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = static_cast<std::byte>(s[i]);
}
inline std::expected<void, error> validate(description d) noexcept {
  const auto width = audio_sample::bytes_per_sample(d.encoding);
  if (!width || !d.channels || !d.sample_rate || d.frame_bytes() > 65535 ||
      std::uint64_t{d.sample_rate} * d.frame_bytes() > 0xffffffffu)
    return std::unexpected(error::malformed_format);
  if (d.channel_mask && std::popcount(d.channel_mask) != d.channels)
    return std::unexpected(error::malformed_format);
  return {};
}
// Incremental preamble scanner. Stops immediately after the first data header;
// payload/trailing bytes remain with the caller. No read ever needs a whole file.
class reader {
  enum class phase { riff, chunk, body, skip, ready, done, failed } phase_ = phase::riff;
  std::array<std::byte, 40> buffer_{};
  std::size_t have_ = 0, need_ = 12;
  std::uint64_t remaining_ = 0, skip_ = 0;
  std::uint32_t chunk_size_ = 0;
  bool have_format_ = false;
  bool have_data_ = false;
  error fault_ = error::truncated;
  description format_{};
  std::uint32_t data_bytes_ = 0;
  std::expected<void, error> parse_format() noexcept {
    if (chunk_size_ < 16)
      return std::unexpected(error::malformed_format);
    auto tag = load_le16(buffer_.data());
    const auto bits = load_le16(buffer_.data() + 14);
    format_.channels = load_le16(buffer_.data() + 2);
    format_.sample_rate = load_le32(buffer_.data() + 4);
    if (chunk_size_ == 17)
      return std::unexpected(error::malformed_format);
    if (chunk_size_ >= 18 && load_le16(buffer_.data() + 16) > chunk_size_ - 18)
      return std::unexpected(error::malformed_format);
    if (tag == 0xfffe) {
      if (chunk_size_ < 40 || load_le16(buffer_.data() + 16) < 22 ||
          load_le16(buffer_.data() + 18) != bits)
        return std::unexpected(error::unsupported);
      format_.channel_mask = load_le32(buffer_.data() + 20);
      constexpr std::array<unsigned, 14> tail{0, 0, 0,    0, 0x10, 0,    0x80,
                                              0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
      for (std::size_t i = 0; i < tail.size(); ++i)
        if (std::to_integer<unsigned>(buffer_[26 + i]) != tail[i])
          return std::unexpected(error::unsupported);
      tag = load_le16(buffer_.data() + 24);
    }
    if (tag == 1) {
      switch (bits) {
      case 8:
        format_.encoding = format::pcm_u8;
        break;
      case 16:
        format_.encoding = format::pcm_s16;
        break;
      case 24:
        format_.encoding = format::pcm_s24;
        break;
      case 32:
        format_.encoding = format::pcm_s32;
        break;
      default:
        return std::unexpected(error::unsupported);
      }
    } else if (tag == 3 && (bits == 32 || bits == 64))
      format_.encoding = bits == 32 ? format::float32 : format::float64;
    else
      return std::unexpected(error::unsupported);
    if (auto r = validate(format_); !r)
      return r;
    if (load_le16(buffer_.data() + 12) != format_.frame_bytes() ||
        load_le32(buffer_.data() + 8) != std::uint64_t{format_.sample_rate} * format_.frame_bytes())
      return std::unexpected(error::malformed_format);
    have_format_ = true;
    return {};
  }
  void fail(error e) noexcept {
    phase_ = phase::failed;
    fault_ = e;
  }
  void chunk() noexcept {
    phase_ = remaining_ == 0 && have_data_ ? phase::done : phase::chunk;
    need_ = 8;
    have_ = 0;
  }

public:
  bool ready() const noexcept { return phase_ == phase::ready; }
  bool complete() const noexcept { return phase_ == phase::done; }
  // Caller has consumed exactly data_bytes() from its transport. The scanner
  // now validates pad/trailing chunks, including rejecting a second data chunk.
  std::expected<void, error> resume_after_data() noexcept {
    if (!ready())
      return std::unexpected(error::malformed_data);
    remaining_ -= data_bytes_;
    skip_ = data_bytes_ & 1u;
    phase_ = phase::skip;
    return {};
  }
  description info() const noexcept { return format_; } // meaningful only when ready
  std::uint32_t data_bytes() const noexcept { return data_bytes_; }
  // Remaining pad/metadata: excludes payload at ready, then decreases as trailer
  // windows are consumed. Zero before a data header has been accepted.
  std::uint64_t trailing_bytes() const noexcept {
    return !have_data_ ? 0 : ready() ? remaining_ - data_bytes_ : remaining_;
  }
  std::size_t window() const noexcept {
    if (phase_ == phase::ready || phase_ == phase::done || phase_ == phase::failed)
      return 0;
    return phase_ == phase::skip ? static_cast<std::size_t>(std::min<std::uint64_t>(skip_, 4096))
                                 : need_ - have_;
  }
  std::expected<std::size_t, error> feed(std::span<const std::byte> bytes) noexcept {
    if (phase_ == phase::failed)
      return std::unexpected(fault_);
    std::size_t used = 0;
    while (!ready() && !complete()) {
      if (phase_ == phase::skip) {
        const auto n = std::min<std::uint64_t>(bytes.size() - used, skip_);
        used += static_cast<std::size_t>(n);
        skip_ -= n;
        remaining_ -= n;
        if (skip_)
          break;
        chunk();
        if (complete())
          break;
        if (remaining_ < 8) {
          fail(error::truncated);
          break;
        }
      }
      const auto n = std::min(need_ - have_, bytes.size() - used);
      if (n)
        std::copy_n(bytes.data() + used, n, buffer_.data() + have_);
      used += n;
      have_ += n;
      if (phase_ != phase::riff)
        remaining_ -= n;
      if (have_ < need_)
        break;
      if (phase_ == phase::riff) {
        if (!id(buffer_.data(), "RIFF") || !id(buffer_.data() + 8, "WAVE")) {
          fail(error::signature);
          break;
        }
        const auto total = load_le32(buffer_.data() + 4);
        if (total < 4) {
          fail(error::chunk_bounds);
          break;
        }
        remaining_ = total - 4;
        chunk();
      } else if (phase_ == phase::chunk) {
        chunk_size_ = load_le32(buffer_.data() + 4);
        const auto padded = std::uint64_t{chunk_size_} + (chunk_size_ & 1u);
        if (padded > remaining_) {
          fail(error::chunk_bounds);
          break;
        }
        if (id(buffer_.data(), "data")) {
          if (have_data_) {
            fail(error::malformed_data);
            break;
          }
          if (!have_format_) {
            fail(error::missing_format);
            break;
          }
          if (chunk_size_ % format_.frame_bytes()) {
            fail(error::malformed_data);
            break;
          }
          data_bytes_ = chunk_size_;
          have_data_ = true;
          phase_ = phase::ready;
        } else if (id(buffer_.data(), "fmt ")) {
          if (have_format_) {
            fail(error::duplicate_format);
            break;
          }
          phase_ = phase::body;
          have_ = 0;
          need_ = std::min<std::size_t>(chunk_size_, 40);
          if (!need_) {
            fail(error::malformed_format);
            break;
          }
          skip_ = padded - need_;
        } else {
          phase_ = phase::skip;
          skip_ = padded;
        }
      } else if (phase_ == phase::body) {
        if (auto r = parse_format(); !r) {
          fail(r.error());
          break;
        }
        phase_ = phase::skip;
      }
      if (phase_ == phase::chunk && remaining_ < 8) {
        fail(error::truncated);
        break;
      }
      if (used == bytes.size() && !(phase_ == phase::skip && !skip_))
        break;
    }
    if (phase_ == phase::failed)
      return std::unexpected(fault_);
    return used;
  }
  std::expected<void, error> finish() noexcept {
    if (phase_ == phase::failed)
      return std::unexpected(fault_);
    if (!ready() && !complete()) {
      fail(error::truncated);
      return std::unexpected(fault_);
    }
    return {};
  }
};
// Writer emits an extensible fmt for >2 channels, PCM >16 bits or a channel mask.
// Float output includes fact. Caller supplies known frame count and header storage.
inline std::size_t header_bytes(description d) noexcept {
  const bool ext = d.channels > 2 || d.channel_mask ||
                   ((d.encoding == format::pcm_s24) || (d.encoding == format::pcm_s32));
  const bool floating = d.encoding == format::float32 || d.encoding == format::float64;
  return 12 + 8 + (ext ? 40 : floating ? 18 : 16) + (floating ? 12 : 0) + 8;
}
inline std::expected<std::size_t, error> write_header(description d, std::uint64_t frames,
                                                      std::span<std::byte> out) noexcept {
  if (auto r = validate(d); !r)
    return std::unexpected(r.error());
  const auto size = header_bytes(d), width = audio_sample::bytes_per_sample(d.encoding);
  if (frames > 0xffffffffu / d.frame_bytes())
    return std::unexpected(error::size_overflow);
  const auto data = frames * d.frame_bytes();
  if (data + (data & 1u) + size - 8 > 0xffffffffu)
    return std::unexpected(error::size_overflow);
  if (out.size() < size)
    return std::unexpected(error::short_output);
  std::fill_n(out.begin(), size, std::byte{});
  put_id(out.data(), "RIFF");
  store_le32(out.data() + 4, static_cast<std::uint32_t>(size - 8 + data + (data & 1u)));
  put_id(out.data() + 8, "WAVE");
  put_id(out.data() + 12, "fmt ");
  const bool floating = d.encoding == format::float32 || d.encoding == format::float64;
  const bool ext = d.channels > 2 || d.channel_mask || d.encoding == format::pcm_s24 ||
                   d.encoding == format::pcm_s32;
  const auto fmt_size = ext ? 40u : floating ? 18u : 16u;
  store_le32(out.data() + 16, fmt_size);
  auto* p = out.data() + 20;
  store_le16(p, ext ? 0xfffeu : floating ? 3u : 1u);
  store_le16(p + 2, d.channels);
  store_le32(p + 4, d.sample_rate);
  store_le32(p + 8, static_cast<std::uint32_t>(d.sample_rate * d.frame_bytes()));
  store_le16(p + 12, static_cast<std::uint16_t>(d.frame_bytes()));
  store_le16(p + 14, static_cast<std::uint16_t>(width * 8));
  if (ext) {
    store_le16(p + 16, 22);
    store_le16(p + 18, static_cast<std::uint16_t>(width * 8));
    store_le32(p + 20, d.channel_mask);
    store_le16(p + 24, floating ? 3u : 1u);
    constexpr std::array<unsigned, 14> tail{0, 0, 0,    0, 0x10, 0,    0x80,
                                            0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
    for (std::size_t i = 0; i < tail.size(); ++i)
      p[26 + i] = static_cast<std::byte>(tail[i]);
  }
  auto offset = 20 + fmt_size;
  if (floating) {
    put_id(out.data() + offset, "fact");
    store_le32(out.data() + offset + 4, 4);
    store_le32(out.data() + offset + 8, static_cast<std::uint32_t>(frames));
    offset += 12;
  }
  put_id(out.data() + offset, "data");
  store_le32(out.data() + offset + 4, static_cast<std::uint32_t>(data));
  return size;
}
} // namespace vtr::wav
