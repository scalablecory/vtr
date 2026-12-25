// The binary frame of the GPSDO HAT's SPI link (design/hardware/gpsdo-hat-protocol.md,
// "Binary frames (SPI)"): sync 0x56 0x54, version 1, type, sequence number, payload
// length (at most 1024), payload, CRC-32C over version to the end of the payload; every
// multi-byte field little-endian.
//
// encode_frame writes one into a caller buffer. frame_decoder takes the bytes of SPI
// transactions in chunks of any size (idle 0x00 bytes, noise, frames split across
// transactions) and returns each frame whose header and CRC check, resynchronizing on the
// sync bytes after anything else; it never allocates and counts each kind of drop.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/hatproto/crc32c.hpp>
#include <vtr/hatproto/error.hpp>

namespace vtr::hatproto {

inline constexpr std::byte sync0{0x56}; // 'V'
inline constexpr std::byte sync1{0x54}; // 'T'
inline constexpr std::uint8_t protocol_version = 1;
inline constexpr std::size_t header_size = 8; // sync, version, type, sequence, length
inline constexpr std::size_t crc_size = 4;
inline constexpr std::size_t max_payload = 1024;
inline constexpr std::size_t max_frame = header_size + max_payload + crc_size;

// The Types table. A frame of a type not listed still decodes (its type is kept), so the
// HAT can answer it with error/unknown_type.
enum class frame_type : std::uint8_t {
  hello = 0x01,
  epoch = 0x10,
  cross = 0x11,
  stability = 0x12,
  receiver = 0x13,
  config = 0x20,
  fw_begin = 0x30,
  fw_chunk = 0x31,
  fw_commit = 0x32,
  fw_status = 0x33,
  gnss_bridge = 0x40,
  ack = 0x7e,
  error = 0x7f,
};

constexpr bool known_type(frame_type t) noexcept {
  switch (t) {
  case frame_type::hello:
  case frame_type::epoch:
  case frame_type::cross:
  case frame_type::stability:
  case frame_type::receiver:
  case frame_type::config:
  case frame_type::fw_begin:
  case frame_type::fw_chunk:
  case frame_type::fw_commit:
  case frame_type::fw_status:
  case frame_type::gnss_bridge:
  case frame_type::ack:
  case frame_type::error:
    return true;
  }
  return false;
}

// A frame's header fields and its payload.
struct frame_view {
  frame_type type{};
  std::uint16_t seq = 0;
  std::span<const std::byte> payload;

  // The record as a T (epoch, cross, ... of payloads.hpp), or why it is not one:
  // `another_kind`, or what decode() found wrong with it.
  template <class T>
  [[nodiscard]] std::expected<T, error> as() const noexcept {
    if (type != T::type)
      return std::unexpected(error::another_kind);
    T record;
    if (const auto read = decode(payload, record); !read)
      return std::unexpected(read.error());
    return record;
  }
};

// Writes the header and CRC around a payload already at out[header_size..): the frame is
// out[0, header_size + payload_size + crc_size).
constexpr size_result seal_frame(std::span<std::byte> out, frame_type type, std::uint16_t seq,
                                 std::size_t payload_size) noexcept {
  if (payload_size > max_payload)
    return std::unexpected(error::too_long);
  const std::size_t total = header_size + payload_size + crc_size;
  if (out.size() < total)
    return std::unexpected(error::no_room);
  out[0] = sync0;
  out[1] = sync1;
  out[2] = std::byte{protocol_version};
  out[3] = static_cast<std::byte>(type);
  store_le16(out.data() + 4, seq);
  store_le16(out.data() + 6, static_cast<std::uint16_t>(payload_size));
  store_le32(out.data() + header_size + payload_size,
             crc32c(out.subspan(2, header_size - 2 + payload_size)));
  return total;
}

// Writes a whole frame; `payload` may lie anywhere, inside `out` included.
inline size_result encode_frame(std::span<std::byte> out, frame_type type, std::uint16_t seq,
                                std::span<const std::byte> payload) noexcept {
  if (payload.size() > max_payload)
    return std::unexpected(error::too_long);
  if (out.size() < header_size + payload.size() + crc_size)
    return std::unexpected(error::no_room);
  if (!payload.empty())
    std::memmove(out.data() + header_size, payload.data(), payload.size());
  return seal_frame(out, type, seq, payload.size());
}

// What the decoder has passed and dropped. A dropped frame candidate counts once, under
// its first fault; the bytes after its sync are searched again, so a frame hidden behind a
// false sync in noise is still found.
struct frame_counters {
  std::uint64_t frames = 0;      // frames returned
  std::uint64_t noise_bytes = 0; // bytes skipped while looking for sync (idle 0x00 included)
  std::uint64_t bad_version = 0; // a sync followed by a version other than 1
  std::uint64_t bad_length = 0;  // a header with a payload length over max_payload
  std::uint64_t bad_crc = 0;     // a whole frame whose CRC does not match
};

class frame_decoder {
public:
  // Consumes bytes from the front of `in` until a frame is complete, and returns it; `in`
  // is advanced past what was used. With no complete frame, consumes all of `in`, keeps
  // a partial frame, and returns nothing. The view points into the decoder and is valid
  // until the next call of next() or reset(). Call again with the rest of `in` (possibly
  // empty: frames already buffered behind a dropped one are returned first) until it
  // returns nothing.
  std::optional<frame_view> next(std::span<const std::byte>& in) noexcept {
    if (delivered_ != 0) {
      drop(delivered_);
      delivered_ = 0;
    }
    for (;;) {
      if (n_ == 0) {
        // Hunt in the input without copying.
        std::size_t i = 0;
        while (i < in.size() && in[i] != sync0)
          ++i;
        counters_.noise_bytes += i;
        in = in.subspan(i);
        if (in.empty())
          return std::nullopt;
      } else if (buf_[0] != sync0) {
        std::size_t i = 1;
        while (i < n_ && buf_[i] != sync0)
          ++i;
        counters_.noise_bytes += i;
        drop(i);
        continue;
      } else if (n_ >= 2 && buf_[1] != sync1) {
        counters_.noise_bytes += 1;
        drop(1);
        continue;
      } else if (n_ >= 3 && buf_[2] != std::byte{protocol_version}) {
        ++counters_.bad_version;
        drop(1);
        continue;
      }
      std::size_t need = header_size;
      if (n_ >= header_size) {
        const std::size_t len = load_le16(buf_.data() + 6);
        if (len > max_payload) {
          ++counters_.bad_length;
          drop(1);
          continue;
        }
        need = header_size + len + crc_size;
        if (n_ >= need) {
          const std::uint32_t want = load_le32(buf_.data() + header_size + len);
          if (crc32c(std::span<const std::byte>(buf_.data() + 2, header_size - 2 + len)) != want) {
            ++counters_.bad_crc;
            drop(1);
            continue;
          }
          ++counters_.frames;
          delivered_ = need;
          return frame_view{static_cast<frame_type>(buf_[3]), load_le16(buf_.data() + 4),
                            std::span<const std::byte>(buf_.data() + header_size, len)};
        }
      }
      if (in.empty())
        return std::nullopt;
      const std::size_t k = need - n_ < in.size() ? need - n_ : in.size();
      std::memcpy(buf_.data() + n_, in.data(), k);
      n_ += k;
      in = in.subspan(k);
    }
  }

  const frame_counters& counters() const noexcept { return counters_; }
  // Bytes held: a partial frame, or frames found behind a dropped one.
  std::size_t buffered() const noexcept { return n_ - delivered_; }
  // Forgets buffered bytes (the counters are kept).
  void reset() noexcept { n_ = delivered_ = 0; }

private:
  void drop(std::size_t k) noexcept {
    n_ -= k;
    if (n_ != 0)
      std::memmove(buf_.data(), buf_.data() + k, n_);
  }

  std::array<std::byte, max_frame> buf_;
  std::size_t n_ = 0;
  std::size_t delivered_ = 0;
  frame_counters counters_;
};

} // namespace vtr::hatproto
