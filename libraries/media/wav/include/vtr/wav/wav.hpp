// The RIFF/WAVE container: an incremental reader of the header chunks around the
// sample data, and a header writer. Sample bytes are converted by audio-sample, and
// files are read and written by the caller; nothing here needs the whole file.
//
// Formats: little-endian PCM 8/16/24/32 bits and IEEE float 32/64, in the classic
// `fmt ` chunk or WAVE_FORMAT_EXTENSIBLE (valid bits equal to the container's, the PCM
// or float subformat GUID). The reader checks every extent (RIFF and chunk sizes,
// padding), channels, rate, byte rate, block alignment, the channel mask's bit count,
// duplicate `fmt ` or `data`, and that the data is whole frames; unknown chunks are
// skipped in bounded windows before and after the data. A classic 16-byte float `fmt `
// and a missing `fact` are accepted on input; the writer always emits the extended
// float `fmt ` and `fact` (WAVE_FORMAT_EXTENSIBLE for more than two channels, PCM
// above 16 bits or a channel mask). Its input is untrusted
// (fuzzed by `wav_fuzz`). Not supported: compression, RIFX, RF64/BW64, `wavl`, packed
// valid bits, more than one data chunk, keeping metadata.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/wav/error.hpp> // IWYU pragma: export

namespace vtr::wav {
using audio_sample::format;
// What the size of the file and of its data are as long as nobody knows them.
inline constexpr std::uint32_t unknown_size = 0xffffffff;
// A stream's sample format: encoding, channel count, frames per second and the
// speaker mask (one bit per channel when given).
struct description {
  format encoding = format::pcm_s16;
  std::uint16_t channels = 0;
  std::uint32_t sample_rate = 0;
  std::uint32_t channel_mask = 0; // zero means unspecified
  std::size_t frame_bytes() const noexcept {
    return channels * audio_sample::bytes_per_sample(encoding);
  }
};
// True when the four bytes at `p` are the chunk id `s` (four characters).
inline bool id(const std::byte* p, const char* s) noexcept {
  for (unsigned i = 0; i < 4; ++i)
    if (p[i] != static_cast<std::byte>(s[i]))
      return false;
  return true;
}
// Writes the four-character chunk id `s` at `p`.
inline void put_id(std::byte* p, const char* s) noexcept {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = static_cast<std::byte>(s[i]);
}
// `malformed_format` unless the encoding is known, channels and rate are nonzero, a
// frame is at most 65535 bytes, the byte rate fits 32 bits, and a nonzero channel mask
// has one bit per channel.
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
//
// Use: offer at least `window()` bytes to `feed` (it takes what it needs and says how
// many) until `ready()`; read `info()` and exactly `data_bytes()` of sample data from
// the transport yourself; call `resume_after_data()`; feed the pad and trailing chunks
// until `complete()`; `finish()` at end of input says whether the file ended where it
// may. A failure is sticky: every later `feed` and `finish` returns it.
//
// Two kinds of file are not as they should be and are read all the same: one whose last pad
// byte is missing, in the file or in the RIFF size, and one whose two sizes are both
// `unknown_size`, as a program leaves them that writes to a pipe, or that stopped in the
// middle of a recording (`open_ended`).
class reader {
  // Where the scan is: the 12-byte RIFF header, a chunk header, the `fmt ` body,
  // skipping bytes, stopped at the data, past the last chunk, or failed.
  enum class phase { riff, chunk, body, skip, ready, done, failed } phase_ = phase::riff;
  // The header or `fmt ` body being assembled (at most 40 bytes are kept), how much of
  // it has arrived and how much the current phase needs.
  std::array<std::byte, 40> buffer_{};
  std::size_t have_ = 0, need_ = 12;
  // Bytes of the RIFF body not yet scanned (payload included until resumed), and bytes
  // left to skip in the current chunk.
  std::uint64_t remaining_ = 0, skip_ = 0;
  // The size field of the chunk being read.
  std::uint32_t chunk_size_ = 0;
  // Both sizes, of the file and of its data, are `unknown_size`. Until the data it is only
  // the file's.
  bool open_ = false;
  bool have_format_ = false;
  bool have_data_ = false;
  // The sticky failure (meaningful in phase failed).
  error fault_ = error::truncated;
  // The parsed format and the data chunk's size.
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
  // Stopped just after the data chunk's header; the payload is the caller's to read.
  bool ready() const noexcept { return phase_ == phase::ready; }
  // Every chunk after the data has been scanned to the end of the RIFF body.
  bool complete() const noexcept { return phase_ == phase::done; }
  // Caller has consumed exactly data_bytes() from its transport. The scanner
  // now validates pad/trailing chunks, including rejecting a second data chunk.
  std::expected<void, error> resume_after_data() noexcept {
    if (!ready())
      return std::unexpected(error::malformed_data);
    remaining_ -= data_bytes_;
    skip_ = std::min<std::uint64_t>(open_ ? 0 : data_bytes_ & 1u, remaining_);
    phase_ = phase::skip;
    return {};
  }
  // The file does not say how long its sound is: `data_bytes()` is `unknown_size`, and the
  // sound goes on to the end of the input. Meaningful only when ready or later.
  bool open_ended() const noexcept { return open_; }
  description info() const noexcept { return format_; } // meaningful only when ready
  std::uint32_t data_bytes() const noexcept { return data_bytes_; }
  // Remaining pad/metadata: excludes payload at ready, then decreases as trailer
  // windows are consumed. Zero before a data header has been accepted.
  std::uint64_t trailing_bytes() const noexcept {
    return !have_data_ ? 0 : ready() ? remaining_ - data_bytes_ : remaining_;
  }
  // How many bytes the next `feed` can use: the rest of the header being assembled, or
  // up to 4096 bytes of a chunk being skipped; 0 when ready, complete or failed.
  std::size_t window() const noexcept {
    if (phase_ == phase::ready || phase_ == phase::done || phase_ == phase::failed)
      return 0;
    return phase_ == phase::skip ? static_cast<std::size_t>(std::min<std::uint64_t>(skip_, 4096))
                                 : need_ - have_;
  }
  // Scans the next bytes of the file and returns how many it used; it stops at the
  // data header (`ready`), at the end of the RIFF body (`complete`) or when `bytes`
  // runs out. Bytes not used belong to the caller (the payload, after `ready`). Any
  // `error` but `short_output` and `size_overflow`; sticky.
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
        open_ = total == unknown_size;
        chunk();
      } else if (phase_ == phase::chunk) {
        chunk_size_ = load_le32(buffer_.data() + 4);
        const auto padded = std::uint64_t{chunk_size_} + (chunk_size_ & 1u);
        const bool data = id(buffer_.data(), "data");
        if (data)
          open_ = open_ && chunk_size_ == unknown_size;
        if (data && open_)
          remaining_ = chunk_size_;
        else if (padded > remaining_ && !(data && chunk_size_ == remaining_)) {
          fail(error::chunk_bounds);
          break;
        }
        if (data) {
          if (have_data_) {
            fail(error::malformed_data);
            break;
          }
          if (!have_format_) {
            fail(error::missing_format);
            break;
          }
          if (!open_ && chunk_size_ % format_.frame_bytes()) {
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
  // At end of input: success when ready or complete (it cannot know whether the caller
  // read the payload), otherwise `truncated` (sticky), or the earlier failure.
  std::expected<void, error> finish() noexcept {
    if (phase_ == phase::failed)
      return std::unexpected(fault_);
    if (phase_ == phase::skip && have_data_ && remaining_ == 1 && skip_ == 1 &&
        chunk_size_ % 2 == 1)
      phase_ = phase::done; // only the last pad byte is missing
    if (!ready() && !complete()) {
      fail(error::truncated);
      return std::unexpected(fault_);
    }
    return {};
  }
};
// Writer emits an extensible fmt for >2 channels, PCM >16 bits or a channel mask.
// Float output includes fact. Caller supplies known frame count and header storage.
// The size of the header `write_header` writes for `d` (not validated).
inline std::size_t header_bytes(description d) noexcept {
  const bool ext = d.channels > 2 || d.channel_mask ||
                   ((d.encoding == format::pcm_s24) || (d.encoding == format::pcm_s32));
  const bool floating = d.encoding == format::float32 || d.encoding == format::float64;
  return 12 + 8 + (ext ? 40 : floating ? 18 : 16) + (floating ? 12 : 0) + 8;
}
// Writes the RIFF, `fmt ` (and for float, `fact`) and data chunk headers for `frames`
// frames of `d` into `out` and returns their size. The caller then writes the payload
// and, when its size is odd, one pad byte. Errors: `validate`'s, `size_overflow` when
// the RIFF size exceeds 32 bits, `short_output` when `out` is smaller than
// `header_bytes(d)` (nothing written then).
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
