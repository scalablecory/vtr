// HTTP/3's frames, stream types, settings and error codes (RFC 9114 6.2, 7, 8.1), as
// plain data and codecs: no streams, no QUIC. A frame is a variable-length type, a
// variable-length payload length and the payload (7.1); a frame_reader splits a stream's
// bytes into frame headers and payload pieces as they arrive, so that a payload is never
// gathered unless its frame needs it (decision 0125 item 5). Integers are QUIC's
// variable-length integers (RFC 9000 16), through quic's reader and writer.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::http3 {

// Frame types (RFC 9114 7.2).
namespace frame_type {
inline constexpr std::uint64_t data = 0x00;
inline constexpr std::uint64_t headers = 0x01;
inline constexpr std::uint64_t cancel_push = 0x03;
inline constexpr std::uint64_t settings = 0x04;
inline constexpr std::uint64_t push_promise = 0x05;
inline constexpr std::uint64_t goaway = 0x07;
inline constexpr std::uint64_t max_push_id = 0x0d;
} // namespace frame_type

// HTTP/2's frame types with no HTTP/3 meaning (RFC 9114 7.2.8, 11.2.1): PRIORITY, PING,
// WINDOW_UPDATE and CONTINUATION. Receiving one is H3_FRAME_UNEXPECTED.
constexpr bool reserved_http2_frame(std::uint64_t type) noexcept {
  return type == 0x02 || type == 0x06 || type == 0x08 || type == 0x09;
}

// Unidirectional stream types (RFC 9114 6.2; RFC 9204 4.2).
namespace stream_type {
inline constexpr std::uint64_t control = 0x00;
inline constexpr std::uint64_t push = 0x01;
inline constexpr std::uint64_t qpack_encoder = 0x02;
inline constexpr std::uint64_t qpack_decoder = 0x03;
} // namespace stream_type

// Setting identifiers (RFC 9114 7.2.4.1; RFC 9204 5).
namespace setting {
inline constexpr std::uint64_t qpack_max_table_capacity = 0x01;
inline constexpr std::uint64_t max_field_section_size = 0x06;
inline constexpr std::uint64_t qpack_blocked_streams = 0x07;
} // namespace setting

// HTTP/2's setting identifiers that HTTP/3 reserves (RFC 9114 7.2.4.1, 11.2.2): 0x00 and
// 0x02 to 0x05. Receiving one is H3_SETTINGS_ERROR.
constexpr bool reserved_http2_setting(std::uint64_t id) noexcept {
  return id == 0x00 || (id >= 0x02 && id <= 0x05);
}

// Error codes (RFC 9114 8.1), and QPACK's (RFC 9204 6), for RESET_STREAM, STOP_SENDING
// and CONNECTION_CLOSE.
enum class error_code : std::uint64_t {
  no_error = 0x100,
  general_protocol_error = 0x101,
  internal_error = 0x102,
  stream_creation_error = 0x103,
  closed_critical_stream = 0x104,
  frame_unexpected = 0x105,
  frame_error = 0x106,
  excessive_load = 0x107,
  id_error = 0x108,
  settings_error = 0x109,
  missing_settings = 0x10a,
  request_rejected = 0x10b,
  request_cancelled = 0x10c,
  request_incomplete = 0x10d,
  message_error = 0x10e,
  connect_error = 0x10f,
  version_fallback = 0x110,
  qpack_decompression_failed = 0x200,
  qpack_encoder_stream_error = 0x201,
  qpack_decoder_stream_error = 0x202,
};

constexpr std::uint64_t code(error_code error) noexcept {
  return static_cast<std::uint64_t>(error);
}

// The settings one side sends (RFC 9114 7.2.4.1). An unsent setting has its default:
// no limit on the field section, and QPACK without a dynamic table.
struct settings {
  static constexpr std::uint64_t unlimited = ~std::uint64_t{0};
  std::uint64_t max_field_section_size = unlimited;
  std::uint64_t qpack_max_table_capacity = 0;
  std::uint64_t qpack_blocked_streams = 0;
};

// Applies one setting from a peer's SETTINGS frame into `out`. `out_seen` records the
// known identifiers already applied (bits the function owns; start at 0). Returns
// error_code::no_error, or settings_error for a duplicate (7.2.4) or a reserved HTTP/2
// identifier (7.2.4.1). An unknown identifier is ignored (7.2.4, 9).
error_code apply_setting(settings& out, std::uint64_t id, std::uint64_t value,
                         std::uint32_t& out_seen) noexcept;

// The most octets a frame header takes: two 8-octet integers.
inline constexpr std::size_t max_frame_header_size = 16;

// Writes a frame header (type, payload length) into `out`, at least
// max_frame_header_size octets. Returns the octets written.
std::size_t write_frame_header(std::byte* out, std::uint64_t type, std::uint64_t length) noexcept;

// The octets write_settings writes for `values`.
std::size_t settings_frame_size(const settings& values) noexcept;
// Writes a whole SETTINGS frame for `values`: each setting that differs from its default,
// in the order of `settings`'s fields. `out` holds settings_frame_size(values) octets.
std::size_t write_settings(std::byte* out, const settings& values) noexcept;

// Writes a whole frame whose payload is one integer (GOAWAY, MAX_PUSH_ID, CANCEL_PUSH),
// at most max_frame_header_size + 8 octets.
std::size_t write_integer_frame(std::byte* out, std::uint64_t type, std::uint64_t value) noexcept;

// Reads one integer that is a frame's whole payload; false when the payload is not
// exactly one integer (H3_FRAME_ERROR, 7.1).
bool read_integer_payload(std::span<const std::byte> payload, std::uint64_t& out) noexcept;

// What frame_reader::next found.
struct frame_piece {
  // Which of the three a piece is.
  enum class kind : std::uint8_t {
    more,    // nothing yet: the input ended inside a frame header (all of it taken)
    header,  // a frame header: `type` and `length`; payload pieces follow
    payload, // `bytes` of the current frame's payload
  };
  kind what = kind::more;
  std::uint64_t type = 0;
  std::uint64_t length = 0;
  std::span<const std::byte> bytes{}; // payload: a view into the input
  bool last = false;                  // the frame ends here (header: an empty payload)
  std::size_t used = 0;               // octets of the input taken
};

// Splits a stream's bytes into frames. Feed it the stream's bytes in order, as many
// times as next() takes less than all of them; a frame header cut by the end of the
// input is kept here (at most max_frame_header_size octets). Any octet sequence is a
// sequence of frames, so there is no error here: what a frame may be, and where, is the
// caller's (RFC 9114 7.1, 7.2).
class frame_reader {
public:
  frame_piece next(std::span<const std::byte> in) noexcept;
  // In a frame's payload: the octets of it still to come.
  [[nodiscard]] std::uint64_t remaining() const noexcept { return left_; }
  [[nodiscard]] bool in_payload() const noexcept { return in_payload_; }
  // Octets of a frame header held from an earlier input (0 between frames).
  [[nodiscard]] std::size_t held() const noexcept { return have_; }

private:
  std::array<std::byte, max_frame_header_size> header_{}; // a header cut by the input
  std::uint8_t have_ = 0;                                 // octets of it in header_
  bool in_payload_ = false;                               // set by a header, until `last`
  std::uint64_t type_ = 0, left_ = 0;                     // the current frame
};

} // namespace vtr::http3
