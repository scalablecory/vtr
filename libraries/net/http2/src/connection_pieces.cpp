// The HTTP/2 connection's frames longer than the caller's input, taken in pieces as their
// octets arrive (receive's in_full; connection.hpp, "Input"). A frame's header and fixed
// part are checked as a whole frame's are, by the same functions (connection_receive.cpp,
// connection_headers.cpp); only the payload after them comes in pieces.
#include <algorithm>
#include <vtr/http2/connection.hpp>

namespace vtr::http2 {

// `p` holds at least min_full_input - 9 octets of the payload, so every fixed part below
// (at most 8) is whole in it; the frame is longer than `p`.
event connection::start_piece(const frame_header& h, std::span<const std::byte> p,
                              std::size_t& taken) noexcept {
  taken = 0;
  if (out_of_order(h))
    return fail(error_code::protocol_error);
  piece_ = {.kind = piece_kind::skip, .header = h, .left = h.length};
  event ev;
  switch (h.type) {
  case frame_type::data: {
    std::uint32_t pad = 0, pad_length = 0;
    if (h.stream != 0 && (h.flags & flags::padded)) {
      pad = static_cast<std::uint8_t>(p[0]);
      pad_length = 1;
    }
    taken = pad_length;
    // Padding as long as the rest is refused by start_data (its whole length as the data).
    const std::uint32_t data_size =
        pad < h.length - pad_length ? h.length - pad_length - pad : h.length;
    stream_record* s = nullptr;
    bool deliver = false;
    ev = start_data(h, data_size, s, deliver);
    if (deliver)
      piece_ = {.kind = piece_kind::data, .header = h, .left = h.length, .pad = pad};
    break;
  }
  case frame_type::headers: {
    std::size_t prefix = 0, pad = 0;
    ev = start_headers(h, p, prefix, pad);
    taken = prefix;
    piece_ = {.kind = piece_kind::block,
              .header = h,
              .left = h.length,
              .pad = static_cast<std::uint32_t>(pad)};
    break;
  }
  case frame_type::continuation:
    ev = start_continuation(h);
    piece_.kind = piece_kind::block;
    break;
  case frame_type::settings: {
    bool first = false;
    ev = start_settings(h, first); // an acknowledgement this long is a FRAME_SIZE_ERROR
    piece_ = {.kind = piece_kind::settings, .first_settings = first, .header = h, .left = h.length};
    break;
  }
  case frame_type::goaway:
    ev = on_goaway(h, p.first(8)); // its payload is then skipped, the debug data dropped
    break;
  case frame_type::priority_update: {
    // A value longer than the input is not kept: the update is ignored (RFC 9218 2: a
    // priority signal is a hint), after the checks of its stream.
    std::uint32_t id = 0;
    ev = priority_update_target(h, p.first(4), id);
    break;
  }
  case frame_type::priority:
  case frame_type::rst_stream:
  case frame_type::push_promise:
  case frame_type::ping:
  case frame_type::window_update:
    // Never this long: their own checks refuse the length (or the type).
    ev = on_frame(h, p);
    break;
  default: // unknown types are ignored (4.1, 5.5)
    if (!spend_control())
      ev = fail(error_code::enhance_your_calm);
    break;
  }
  piece_.left -= static_cast<std::uint32_t>(taken); // after a failure receive takes no more
  return ev;
}

event connection::take_piece(std::span<const std::byte> p, std::size_t& taken) noexcept {
  // Payload octets still to come before the padding.
  const std::uint32_t payload = piece_.left > piece_.pad ? piece_.left - piece_.pad : 0;
  std::size_t n = std::min<std::size_t>(p.size(), piece_.left);
  if (piece_.kind == piece_kind::settings)
    n -= n % 6; // whole entries only
  taken = n;    // 0: a settings entry still incomplete in `p`
  const std::span<const std::byte> body = p.first(std::min<std::size_t>(n, payload));
  piece_.left -= static_cast<std::uint32_t>(n);
  const bool last = piece_.left == 0;
  const frame_header h = piece_.header;
  const piece_kind kind = piece_.kind;
  const bool first_settings = piece_.first_settings;
  if (last)
    piece_ = {};
  switch (kind) {
  case piece_kind::data: {
    // A stream the caller reset meanwhile takes no more: its octets go back to the window.
    stream_record* s = streams_.find(h.stream);
    if (s == nullptr) {
      conn_unacked_ += static_cast<std::uint32_t>(body.size());
      return {};
    }
    return data_event(s, h.stream, body, last && (h.flags & flags::end_stream) != 0);
  }
  case piece_kind::block:
    append_block(body);
    if (last && (h.flags & flags::end_headers))
      return on_gathered_block();
    return {};
  case piece_kind::settings:
    if (event e = settings_entries(body, first_settings); e.kind != event_kind::none)
      return e;
    return last ? end_settings(first_settings) : event{};
  default:
    return {};
  }
}

} // namespace vtr::http2
