// HTTP/2 framing (RFC 9113 4, 6, 7; RFC 9218 7.1): frame header, types, flags, error codes,
// settings, and writers for the frames a connection sends. Parsing of payloads is in the
// connection (connection.hpp), which owns the rules about which frame may come when.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace vtr::http2 {

enum class frame_type : std::uint8_t {
  data = 0x0,
  headers = 0x1,
  priority = 0x2,
  rst_stream = 0x3,
  settings = 0x4,
  push_promise = 0x5,
  ping = 0x6,
  goaway = 0x7,
  window_update = 0x8,
  continuation = 0x9,
  altsvc = 0xa,           // RFC 7838 4: sent by a server, ignored on receipt (an unknown type's)
  priority_update = 0x10, // RFC 9218 7.1
};

namespace flags {
inline constexpr std::uint8_t end_stream = 0x1;
inline constexpr std::uint8_t ack = 0x1;
inline constexpr std::uint8_t end_headers = 0x4;
inline constexpr std::uint8_t padded = 0x8;
inline constexpr std::uint8_t priority = 0x20;
} // namespace flags

// RFC 9113 7.
enum class error_code : std::uint32_t {
  no_error = 0x0,
  protocol_error = 0x1,
  internal_error = 0x2,
  flow_control_error = 0x3,
  settings_timeout = 0x4,
  stream_closed = 0x5,
  frame_size_error = 0x6,
  refused_stream = 0x7,
  cancel = 0x8,
  compression_error = 0x9,
  connect_error = 0xa,
  enhance_your_calm = 0xb,
  inadequate_security = 0xc,
  http_1_1_required = 0xd,
};

// RFC 9113 6.5.2; RFC 8441 (8, not offered); RFC 9218 2.1 (9).
enum class setting_id : std::uint16_t {
  header_table_size = 0x1,
  enable_push = 0x2,
  max_concurrent_streams = 0x3,
  initial_window_size = 0x4,
  max_frame_size = 0x5,
  max_header_list_size = 0x6,
  no_rfc7540_priorities = 0x9,
};

inline constexpr std::size_t frame_header_size = 9;
inline constexpr std::string_view client_preface = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
inline constexpr std::uint32_t max_window = 0x7fffffff; // 2^31 - 1
inline constexpr std::uint32_t default_window = 65535;
inline constexpr std::uint32_t min_max_frame_size = 16384;    // 2^14
inline constexpr std::uint32_t max_max_frame_size = 16777215; // 2^24 - 1
inline constexpr std::uint32_t max_stream_id = 0x7fffffff;

struct frame_header {
  std::uint32_t length = 0;
  frame_type type = frame_type::data;
  std::uint8_t flags = 0;
  std::uint32_t stream = 0; // the reserved bit is ignored on receipt (4.1)
};

constexpr std::uint32_t read_u32(const std::byte* p) noexcept {
  return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
         static_cast<std::uint32_t>(p[2]) << 8 | static_cast<std::uint32_t>(p[3]);
}
constexpr void write_u32(std::byte* p, std::uint32_t v) noexcept {
  p[0] = static_cast<std::byte>(v >> 24);
  p[1] = static_cast<std::byte>(v >> 16);
  p[2] = static_cast<std::byte>(v >> 8);
  p[3] = static_cast<std::byte>(v);
}

constexpr frame_header read_frame_header(const std::byte* p) noexcept {
  frame_header h;
  h.length = static_cast<std::uint32_t>(p[0]) << 16 | static_cast<std::uint32_t>(p[1]) << 8 |
             static_cast<std::uint32_t>(p[2]);
  h.type = static_cast<frame_type>(p[3]);
  h.flags = static_cast<std::uint8_t>(p[4]);
  h.stream = read_u32(p + 5) & 0x7fffffff;
  return h;
}

constexpr std::size_t write_frame_header(std::byte* p, const frame_header& h) noexcept {
  p[0] = static_cast<std::byte>(h.length >> 16);
  p[1] = static_cast<std::byte>(h.length >> 8);
  p[2] = static_cast<std::byte>(h.length);
  p[3] = static_cast<std::byte>(h.type);
  p[4] = static_cast<std::byte>(h.flags);
  write_u32(p + 5, h.stream & 0x7fffffff);
  return frame_header_size;
}

struct setting {
  setting_id id;
  std::uint32_t value;
};

// Writers: each writes one whole frame at `p` and returns its size.
constexpr std::size_t write_settings(std::byte* p, std::span<const setting> s) noexcept {
  write_frame_header(p, {static_cast<std::uint32_t>(s.size() * 6), frame_type::settings, 0, 0});
  std::size_t n = frame_header_size;
  for (const setting& x : s) {
    p[n] = static_cast<std::byte>(static_cast<std::uint16_t>(x.id) >> 8);
    p[n + 1] = static_cast<std::byte>(static_cast<std::uint16_t>(x.id));
    write_u32(p + n + 2, x.value);
    n += 6;
  }
  return n;
}
constexpr std::size_t write_settings_ack(std::byte* p) noexcept {
  return write_frame_header(p, {0, frame_type::settings, flags::ack, 0});
}
constexpr std::size_t write_ping(std::byte* p, const std::byte (&opaque)[8], bool ack) noexcept {
  write_frame_header(p, {8, frame_type::ping, ack ? flags::ack : std::uint8_t{0}, 0});
  for (int i = 0; i < 8; ++i)
    p[frame_header_size + i] = opaque[i];
  return frame_header_size + 8;
}
constexpr std::size_t write_window_update(std::byte* p, std::uint32_t stream,
                                          std::uint32_t increment) noexcept {
  write_frame_header(p, {4, frame_type::window_update, 0, stream});
  write_u32(p + frame_header_size, increment & 0x7fffffff);
  return frame_header_size + 4;
}
constexpr std::size_t write_rst_stream(std::byte* p, std::uint32_t stream, error_code e) noexcept {
  write_frame_header(p, {4, frame_type::rst_stream, 0, stream});
  write_u32(p + frame_header_size, static_cast<std::uint32_t>(e));
  return frame_header_size + 4;
}
constexpr std::size_t write_goaway(std::byte* p, std::uint32_t last_stream, error_code e) noexcept {
  write_frame_header(p, {8, frame_type::goaway, 0, 0});
  write_u32(p + frame_header_size, last_stream & 0x7fffffff);
  write_u32(p + frame_header_size + 4, static_cast<std::uint32_t>(e));
  return frame_header_size + 8;
}
// A PRIORITY_UPDATE (RFC 9218 7.1) for `stream` with a Priority field value.
constexpr std::size_t write_priority_update(std::byte* p, std::uint32_t stream,
                                            std::string_view value) noexcept {
  write_frame_header(
      p, {static_cast<std::uint32_t>(4 + value.size()), frame_type::priority_update, 0, 0});
  write_u32(p + frame_header_size, stream & 0x7fffffff);
  for (std::size_t i = 0; i < value.size(); ++i)
    p[frame_header_size + 4 + i] = static_cast<std::byte>(value[i]);
  return frame_header_size + 4 + value.size();
}
// An ALTSVC frame (RFC 7838 4) on `stream` at `out`: the Origin-Len, `origin` (an origin's
// ASCII serialization on stream 0, empty on another stream) and an Alt-Svc field value. The
// caller keeps `origin` under 2^16 octets and the frame under the peer's frame size.
inline std::size_t write_altsvc(std::byte* out, std::uint32_t stream, std::string_view origin,
                                std::string_view value) noexcept {
  const std::size_t length = 2 + origin.size() + value.size();
  write_frame_header(out, {static_cast<std::uint32_t>(length), frame_type::altsvc, 0, stream});
  std::byte* at = out + frame_header_size;
  at[0] = static_cast<std::byte>(origin.size() >> 8);
  at[1] = static_cast<std::byte>(origin.size());
  std::memcpy(at + 2, origin.data(), origin.size());
  std::memcpy(at + 2 + origin.size(), value.data(), value.size());
  return frame_header_size + length;
}

} // namespace vtr::http2
