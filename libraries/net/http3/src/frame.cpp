// HTTP/3's frame codecs (frame.hpp): settings, frame headers, one-integer frames, and the
// frame reader.
#include <algorithm>
#include <cstring>
#include <vtr/http3/frame.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::http3 {

error_code apply_setting(settings& out, std::uint64_t id, std::uint64_t value,
                         std::uint32_t& out_seen) noexcept {
  if (reserved_http2_setting(id))
    return error_code::settings_error;
  std::uint32_t bit = 0;
  std::uint64_t* field = nullptr;
  switch (id) {
  case setting::qpack_max_table_capacity:
    bit = 1;
    field = &out.qpack_max_table_capacity;
    break;
  case setting::max_field_section_size:
    bit = 2;
    field = &out.max_field_section_size;
    break;
  case setting::qpack_blocked_streams:
    bit = 4;
    field = &out.qpack_blocked_streams;
    break;
  default:
    return error_code::no_error; // unknown, or a reserved greasing value (7.2.4.1)
  }
  if (out_seen & bit)
    return error_code::settings_error;
  out_seen |= bit;
  *field = value;
  return error_code::no_error;
}

std::size_t write_frame_header(std::byte* out, std::uint64_t type, std::uint64_t length) noexcept {
  quic::writer w(std::span<std::byte>(out, max_frame_header_size));
  w.varint(type);
  w.varint(length);
  return w.size();
}

namespace {

// The settings `s` sends: those that differ from their defaults.
template <class Each>
void each_setting(const settings& s, Each&& each) noexcept {
  const settings defaults;
  if (s.qpack_max_table_capacity != defaults.qpack_max_table_capacity)
    each(setting::qpack_max_table_capacity, s.qpack_max_table_capacity);
  if (s.max_field_section_size != defaults.max_field_section_size)
    each(setting::max_field_section_size, s.max_field_section_size);
  if (s.qpack_blocked_streams != defaults.qpack_blocked_streams)
    each(setting::qpack_blocked_streams, s.qpack_blocked_streams);
}

std::uint64_t settings_payload_size(const settings& s) noexcept {
  std::uint64_t n = 0;
  each_setting(s, [&](std::uint64_t id, std::uint64_t value) {
    n += quic::varint_size(id) + quic::varint_size(value);
  });
  return n;
}

} // namespace

std::size_t settings_frame_size(const settings& values) noexcept {
  const std::uint64_t payload = settings_payload_size(values);
  // Three settings of two integers each: at most 48 octets of payload.
  return quic::varint_size(frame_type::settings) + quic::varint_size(payload) +
         static_cast<std::size_t>(payload);
}

std::size_t write_settings(std::byte* out, const settings& values) noexcept {
  const std::size_t size = settings_frame_size(values);
  quic::writer w(std::span<std::byte>(out, size));
  w.varint(frame_type::settings);
  w.varint(settings_payload_size(values));
  each_setting(values, [&](std::uint64_t id, std::uint64_t value) {
    w.varint(id);
    w.varint(value);
  });
  return w.size();
}

std::size_t write_integer_frame(std::byte* out, std::uint64_t type, std::uint64_t value) noexcept {
  quic::writer w(std::span<std::byte>(out, max_frame_header_size + 8));
  w.varint(type);
  w.varint(quic::varint_size(value));
  w.varint(value);
  return w.size();
}

bool read_integer_payload(std::span<const std::byte> payload, std::uint64_t& out) noexcept {
  quic::reader r(payload);
  return r.varint(out) && r.empty();
}

frame_piece frame_reader::next(std::span<const std::byte> in) noexcept {
  frame_piece piece;
  if (in_payload_) {
    const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(left_, in.size()));
    left_ -= n;
    piece.what = frame_piece::kind::payload;
    piece.type = type_;
    piece.bytes = in.first(n);
    piece.used = n;
    piece.last = left_ == 0;
    in_payload_ = !piece.last;
    return piece;
  }
  // A header: the held octets and what the input adds, up to a whole header.
  const std::size_t room = max_frame_header_size - have_;
  const std::size_t take = std::min(room, in.size());
  std::array<std::byte, max_frame_header_size> buf;
  std::memcpy(buf.data(), header_.data(), have_);
  if (take != 0)
    std::memcpy(buf.data() + have_, in.data(), take);
  quic::reader r(std::span<const std::byte>(buf.data(), have_ + take));
  std::uint64_t type = 0, length = 0;
  if (!r.varint(type) || !r.varint(length)) {
    // Cut by the end of the input: hold it all (a header is at most 16 octets).
    if (take != 0)
      std::memcpy(header_.data() + have_, in.data(), take);
    have_ = static_cast<std::uint8_t>(have_ + take);
    piece.used = take;
    return piece;
  }
  piece.what = frame_piece::kind::header;
  piece.type = type;
  piece.length = length;
  piece.used = r.position() - have_;
  piece.last = length == 0;
  have_ = 0;
  type_ = type;
  left_ = length;
  in_payload_ = length != 0;
  return piece;
}

} // namespace vtr::http3
