// QUIC frames (RFC 9000 12.4, 19): one parser for every frame type of version 1 and a
// writer per type. parse_frame reads one frame from a decrypted payload and checks what
// the frame alone can say (encoding, lengths, the 2^62 offset ceiling, ACK ranges that
// would go below zero, the stream count ceiling, connection ID lengths); what depends on
// connection state is the connection's to check. Payload bytes (STREAM and CRYPTO data,
// tokens, reasons) are borrowed from the packet.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/quic/types.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::quic {

enum class frame_type : std::uint8_t {
  padding = 0x00,
  ping = 0x01,
  ack = 0x02,
  ack_ecn = 0x03,
  reset_stream = 0x04,
  stop_sending = 0x05,
  crypto = 0x06,
  new_token = 0x07,
  stream = 0x08, // 0x08 to 0x0f: OFF 0x04, LEN 0x02, FIN 0x01
  max_data = 0x10,
  max_stream_data = 0x11,
  max_streams_bidi = 0x12,
  max_streams_uni = 0x13,
  data_blocked = 0x14,
  stream_data_blocked = 0x15,
  streams_blocked_bidi = 0x16,
  streams_blocked_uni = 0x17,
  new_connection_id = 0x18,
  retire_connection_id = 0x19,
  path_challenge = 0x1a,
  path_response = 0x1b,
  connection_close = 0x1c,     // a transport error
  connection_close_app = 0x1d, // an application error
  handshake_done = 0x1e,
};

// ACK ranges, walked from the largest down (RFC 9000 19.3.1). parse_frame has checked
// that no range goes below zero.
class ack_ranges {
public:
  ack_ranges() noexcept = default;
  ack_ranges(std::uint64_t largest, std::uint64_t first, std::uint64_t count,
             std::span<const std::byte> raw) noexcept
      : largest_(largest), first_(first), count_(count), raw_(raw) {}
  // Visits [smallest, largest] pairs in descending order; `f` returns false to stop.
  template <class F>
  void for_each(F&& f) const noexcept {
    std::uint64_t hi = largest_;
    std::uint64_t lo = largest_ - first_;
    if (!f(lo, hi))
      return;
    reader r(raw_);
    for (std::uint64_t i = 0; i < count_; ++i) {
      std::uint64_t gap = 0, len = 0;
      if (!r.varint(gap) || !r.varint(len))
        return;
      hi = lo - gap - 2;
      lo = hi - len;
      if (!f(lo, hi))
        return;
    }
  }
  [[nodiscard]] std::uint64_t largest() const noexcept { return largest_; }
  [[nodiscard]] std::uint64_t smallest_of_first() const noexcept { return largest_ - first_; }
  [[nodiscard]] std::uint64_t count() const noexcept { return count_ + 1; }

private:
  std::uint64_t largest_ = 0, first_ = 0, count_ = 0;
  std::span<const std::byte> raw_;
};

struct frame {
  frame_type type = frame_type::padding;
  // The type as sent (0x08 to 0x0f for STREAM; any value for an unknown frame): what a
  // CONNECTION_CLOSE names (19.19). Set even when parsing fails after the type.
  std::uint64_t wire_type = 0;
  // ACK
  ack_ranges acks;
  std::uint64_t ack_delay = 0;
  std::uint64_t ecn[3] = {}; // ECT(0), ECT(1), ECN-CE (ACK_ECN)
  // STREAM, CRYPTO, RESET_STREAM, STOP_SENDING, MAX_STREAM_DATA, STREAM_DATA_BLOCKED
  stream_id stream = 0;
  std::uint64_t offset = 0;
  std::span<const std::byte> data; // STREAM, CRYPTO; NEW_TOKEN's token; CLOSE's reason
  bool fin = false;
  // RESET_STREAM (final size), MAX_* and *_BLOCKED (the limit)
  std::uint64_t value = 0;
  std::uint64_t error_code = 0;  // RESET_STREAM, STOP_SENDING, CONNECTION_CLOSE
  std::uint64_t frame_kind = 0;  // CONNECTION_CLOSE (0x1c): the frame type that failed
  std::uint64_t sequence = 0;    // NEW_CONNECTION_ID, RETIRE_CONNECTION_ID
  std::uint64_t retire_prior_to = 0;
  connection_id cid;
  std::array<std::byte, reset_token_size> reset_token{};
  std::array<std::byte, 8> path_data{}; // PATH_CHALLENGE, PATH_RESPONSE
  std::size_t padding_length = 0;       // PADDING: the run's length
};

// Parses one frame. no_error on success; frame_encoding_error for a malformed or unknown
// frame; protocol_violation for a frame type in a longer encoding than needed (RFC 9000
// 12.4 allows the check).
[[nodiscard]] transport_error parse_frame(reader& r, frame& f) noexcept;

// Ack-eliciting: every frame but ACK, PADDING and CONNECTION_CLOSE (RFC 9002 2).
[[nodiscard]] constexpr bool is_ack_eliciting(frame_type t) noexcept {
  return t != frame_type::ack && t != frame_type::ack_ecn && t != frame_type::padding &&
         t != frame_type::connection_close && t != frame_type::connection_close_app;
}
// Probing frames (RFC 9000 9.1): a packet of only these does not migrate the connection.
[[nodiscard]] constexpr bool is_probing(frame_type t) noexcept {
  return t == frame_type::path_challenge || t == frame_type::path_response ||
         t == frame_type::new_connection_id || t == frame_type::padding;
}

// Writers. Each appends one frame to `w` (whose ok() turns false if it did not fit).
void write_ack(writer& w, std::uint64_t ack_delay, std::span<const std::uint64_t> ranges_desc);
void write_reset_stream(writer& w, stream_id id, std::uint64_t code, std::uint64_t final_size);
void write_stop_sending(writer& w, stream_id id, std::uint64_t code);
void write_crypto(writer& w, std::uint64_t offset, std::span<const std::byte> data);
// The header of a STREAM frame with a Length field (the data follows).
void write_stream_header(writer& w, stream_id id, std::uint64_t offset, std::size_t len,
                         bool fin);
[[nodiscard]] std::size_t stream_header_size(stream_id id, std::uint64_t offset,
                                             std::size_t len) noexcept;
void write_max_data(writer& w, std::uint64_t v);
void write_max_stream_data(writer& w, stream_id id, std::uint64_t v);
void write_max_streams(writer& w, stream_kind k, std::uint64_t v);
void write_data_blocked(writer& w, std::uint64_t v);
void write_stream_data_blocked(writer& w, stream_id id, std::uint64_t v);
void write_streams_blocked(writer& w, stream_kind k, std::uint64_t v);
void write_new_connection_id(writer& w, std::uint64_t seq, std::uint64_t retire_prior_to,
                             std::span<const std::byte> cid,
                             std::span<const std::byte, reset_token_size> token);
void write_retire_connection_id(writer& w, std::uint64_t seq);
void write_path_frame(writer& w, frame_type t, std::span<const std::byte, 8> data);
void write_connection_close(writer& w, bool app, std::uint64_t code, std::uint64_t frame_kind,
                            std::span<const std::byte> reason);
void write_new_token(writer& w, std::span<const std::byte> token);

} // namespace vtr::quic
