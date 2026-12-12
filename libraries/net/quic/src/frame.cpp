// Frame parsing and writing (RFC 9000 19).
#include <algorithm>
#include <vtr/quic/frame.hpp>

namespace vtr::quic {

namespace {
constexpr auto enc = transport_error::frame_encoding_error;

bool stream_end_ok(std::uint64_t offset, std::size_t len) noexcept {
  return offset <= max_varint && len <= max_varint - offset;
}
} // namespace

transport_error parse_frame(reader& r, frame& f) noexcept {
  f = frame{};
  std::uint64_t type = 0;
  std::size_t tlen = 0;
  if (!r.varint(type, &tlen))
    return enc;
  f.wire_type = type;
  if (type > static_cast<std::uint64_t>(frame_type::handshake_done))
    return enc;
  if (tlen != 1)
    return transport_error::protocol_violation;
  const auto t = static_cast<std::uint8_t>(type);
  if (t >= 0x08 && t <= 0x0f) {
    f.type = frame_type::stream;
    std::uint64_t len = 0;
    if (!r.varint(f.stream))
      return enc;
    if ((t & 0x04) && !r.varint(f.offset))
      return enc;
    if (t & 0x02) {
      if (!r.varint(len) || len > r.remaining())
        return enc;
    } else {
      len = r.remaining();
    }
    (void)r.bytes(static_cast<std::size_t>(len), f.data);
    f.fin = (t & 0x01) != 0;
    return stream_end_ok(f.offset, f.data.size()) ? transport_error::no_error : enc;
  }
  f.type = static_cast<frame_type>(t);
  switch (f.type) {
  case frame_type::padding: {
    // A run of PADDING is one frame.
    std::size_t n = 1;
    while (!r.empty() && r.rest()[0] == std::byte{0}) {
      (void)r.skip(1);
      ++n;
    }
    f.padding_length = n;
    return transport_error::no_error;
  }
  case frame_type::ping:
  case frame_type::handshake_done:
    return transport_error::no_error;
  case frame_type::ack:
  case frame_type::ack_ecn: {
    std::uint64_t largest = 0, count = 0, first = 0;
    if (!r.varint(largest) || !r.varint(f.ack_delay) || !r.varint(count) || !r.varint(first))
      return enc;
    if (first > largest)
      return enc;
    const std::span<const std::byte> ranges = r.rest();
    const std::size_t start = r.position();
    std::uint64_t lo = largest - first;
    for (std::uint64_t i = 0; i < count; ++i) {
      std::uint64_t gap = 0, len = 0;
      if (!r.varint(gap) || !r.varint(len))
        return enc;
      // The next range's largest is lo - gap - 2; it and its smallest must not go below 0.
      if (lo < gap + 2 || lo - gap - 2 < len)
        return enc;
      lo = lo - gap - 2 - len;
    }
    f.acks = ack_ranges(largest, first, count, ranges.first(r.position() - start));
    if (f.type == frame_type::ack_ecn) {
      if (!r.varint(f.ecn[0]) || !r.varint(f.ecn[1]) || !r.varint(f.ecn[2]))
        return enc;
    }
    return transport_error::no_error;
  }
  case frame_type::reset_stream:
    return r.varint(f.stream) && r.varint(f.error_code) && r.varint(f.value)
               ? transport_error::no_error
               : enc;
  case frame_type::stop_sending:
    return r.varint(f.stream) && r.varint(f.error_code) ? transport_error::no_error : enc;
  case frame_type::crypto: {
    std::uint64_t len = 0;
    if (!r.varint(f.offset) || !r.varint(len) || len > r.remaining())
      return enc;
    (void)r.bytes(static_cast<std::size_t>(len), f.data);
    return stream_end_ok(f.offset, f.data.size()) ? transport_error::no_error : enc;
  }
  case frame_type::new_token: {
    std::uint64_t len = 0;
    if (!r.varint(len) || len == 0 || len > r.remaining())
      return enc;
    (void)r.bytes(static_cast<std::size_t>(len), f.data);
    return transport_error::no_error;
  }
  case frame_type::max_data:
  case frame_type::data_blocked:
    return r.varint(f.value) ? transport_error::no_error : enc;
  case frame_type::max_stream_data:
  case frame_type::stream_data_blocked:
    return r.varint(f.stream) && r.varint(f.value) ? transport_error::no_error : enc;
  case frame_type::max_streams_bidi:
  case frame_type::max_streams_uni:
  case frame_type::streams_blocked_bidi:
  case frame_type::streams_blocked_uni:
    // A count over 2^60 cannot be a stream count (RFC 9000 19.11, 19.14).
    return r.varint(f.value) && f.value <= max_streams_limit ? transport_error::no_error : enc;
  case frame_type::new_connection_id: {
    std::uint8_t len = 0;
    std::span<const std::byte> id, token;
    if (!r.varint(f.sequence) || !r.varint(f.retire_prior_to) || !r.u8(len) || len < 1 ||
        len > max_cid_length || !r.bytes(len, id) || !r.bytes(reset_token_size, token))
      return enc;
    if (f.retire_prior_to > f.sequence)
      return enc;
    f.cid = connection_id(id);
    std::copy(token.begin(), token.end(), f.reset_token.begin());
    return transport_error::no_error;
  }
  case frame_type::retire_connection_id:
    return r.varint(f.sequence) ? transport_error::no_error : enc;
  case frame_type::path_challenge:
  case frame_type::path_response: {
    std::span<const std::byte> d;
    if (!r.bytes(8, d))
      return enc;
    std::copy(d.begin(), d.end(), f.path_data.begin());
    return transport_error::no_error;
  }
  case frame_type::connection_close:
  case frame_type::connection_close_app: {
    std::uint64_t len = 0;
    if (!r.varint(f.error_code))
      return enc;
    if (f.type == frame_type::connection_close && !r.varint(f.frame_kind))
      return enc;
    if (!r.varint(len) || len > r.remaining())
      return enc;
    (void)r.bytes(static_cast<std::size_t>(len), f.data);
    return transport_error::no_error;
  }
  default:
    return enc;
  }
}

void write_ack(writer& w, std::uint64_t ack_delay, std::span<const std::uint64_t> r) {
  // r: hi0, lo0, hi1, lo1, ... descending and disjoint.
  const std::size_t n = r.size() / 2;
  if (n == 0)
    return;
  w.u8(static_cast<std::uint8_t>(frame_type::ack));
  w.varint(r[0]);
  w.varint(ack_delay);
  w.varint(n - 1);
  w.varint(r[0] - r[1]);
  for (std::size_t i = 1; i < n; ++i) {
    w.varint(r[2 * i - 1] - r[2 * i] - 2); // gap
    w.varint(r[2 * i] - r[2 * i + 1]);     // length
  }
}

void write_reset_stream(writer& w, stream_id id, std::uint64_t code, std::uint64_t final_size) {
  w.u8(static_cast<std::uint8_t>(frame_type::reset_stream));
  w.varint(id);
  w.varint(code);
  w.varint(final_size);
}

void write_stop_sending(writer& w, stream_id id, std::uint64_t code) {
  w.u8(static_cast<std::uint8_t>(frame_type::stop_sending));
  w.varint(id);
  w.varint(code);
}

void write_crypto(writer& w, std::uint64_t offset, std::span<const std::byte> data) {
  w.u8(static_cast<std::uint8_t>(frame_type::crypto));
  w.varint(offset);
  w.varint(data.size());
  w.bytes(data);
}

std::size_t stream_header_size(stream_id id, std::uint64_t offset, std::size_t len) noexcept {
  return 1 + varint_size(id) + (offset ? varint_size(offset) : 0) + varint_size(len);
}

void write_stream_header(writer& w, stream_id id, std::uint64_t offset, std::size_t len,
                         bool fin) {
  w.u8(static_cast<std::uint8_t>(0x08 | (offset ? 0x04 : 0) | 0x02 | (fin ? 0x01 : 0)));
  w.varint(id);
  if (offset)
    w.varint(offset);
  w.varint(len);
}

void write_max_data(writer& w, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(frame_type::max_data));
  w.varint(v);
}
void write_max_stream_data(writer& w, stream_id id, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(frame_type::max_stream_data));
  w.varint(id);
  w.varint(v);
}
void write_max_streams(writer& w, stream_kind k, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(k == stream_kind::bidi ? frame_type::max_streams_bidi
                                                        : frame_type::max_streams_uni));
  w.varint(v);
}
void write_data_blocked(writer& w, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(frame_type::data_blocked));
  w.varint(v);
}
void write_stream_data_blocked(writer& w, stream_id id, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(frame_type::stream_data_blocked));
  w.varint(id);
  w.varint(v);
}
void write_streams_blocked(writer& w, stream_kind k, std::uint64_t v) {
  w.u8(static_cast<std::uint8_t>(k == stream_kind::bidi ? frame_type::streams_blocked_bidi
                                                        : frame_type::streams_blocked_uni));
  w.varint(v);
}
void write_new_connection_id(writer& w, std::uint64_t seq, std::uint64_t retire_prior_to,
                             std::span<const std::byte> cid,
                             std::span<const std::byte, reset_token_size> token) {
  w.u8(static_cast<std::uint8_t>(frame_type::new_connection_id));
  w.varint(seq);
  w.varint(retire_prior_to);
  w.u8(static_cast<std::uint8_t>(cid.size()));
  w.bytes(cid);
  w.bytes(token);
}
void write_retire_connection_id(writer& w, std::uint64_t seq) {
  w.u8(static_cast<std::uint8_t>(frame_type::retire_connection_id));
  w.varint(seq);
}
void write_path_frame(writer& w, frame_type t, std::span<const std::byte, 8> data) {
  w.u8(static_cast<std::uint8_t>(t));
  w.bytes(data);
}
void write_connection_close(writer& w, bool app, std::uint64_t code, std::uint64_t frame_kind,
                            std::span<const std::byte> reason) {
  w.u8(static_cast<std::uint8_t>(app ? frame_type::connection_close_app
                                     : frame_type::connection_close));
  w.varint(code);
  if (!app)
    w.varint(frame_kind);
  w.varint(reason.size());
  w.bytes(reason);
}
void write_new_token(writer& w, std::span<const std::byte> token) {
  w.u8(static_cast<std::uint8_t>(frame_type::new_token));
  w.varint(token.size());
  w.bytes(token);
}

} // namespace vtr::quic
