// QUIC's shared vocabulary: versions, transport error codes (RFC 9000 20.1), encryption
// levels and packet number spaces (RFC 9001 4, RFC 9000 12.3), connection IDs, stream IDs
// (RFC 9000 2.1) and the opaque path address the connection compares (a datagram
// adapter turns its socket's endpoints into these).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::quic {

inline constexpr std::uint32_t version_1 = 0x00000001;
// The smallest datagram a client's Initial travels in, and the size every endpoint must
// support (RFC 9000 14.1).
inline constexpr std::size_t min_initial_datagram = 1200;
inline constexpr std::size_t min_initial_dcid = 8; // a client's first DCID (7.2)
inline constexpr std::size_t max_cid_length = 20;
inline constexpr std::size_t reset_token_size = 16;
// A stateless reset is at least this long (RFC 9000 10.3: 5 bytes of header and padding
// plus the 16-byte token gives 21).
inline constexpr std::size_t min_stateless_reset = 21;

enum class transport_error : std::uint64_t {
  no_error = 0x00,
  internal_error = 0x01,
  connection_refused = 0x02,
  flow_control_error = 0x03,
  stream_limit_error = 0x04,
  stream_state_error = 0x05,
  final_size_error = 0x06,
  frame_encoding_error = 0x07,
  transport_parameter_error = 0x08,
  connection_id_limit_error = 0x09,
  protocol_violation = 0x0a,
  invalid_token = 0x0b,
  application_error = 0x0c,
  crypto_buffer_exceeded = 0x0d,
  key_update_error = 0x0e,
  aead_limit_reached = 0x0f,
  no_viable_path = 0x10,
  crypto_error = 0x100, // + the TLS alert (0x100 to 0x1ff)
};

constexpr transport_error crypto_alert(std::uint8_t alert) noexcept {
  return static_cast<transport_error>(0x100 + alert);
}

// Encryption levels, which are also the packet number spaces (0-RTT is not offered).
enum class level : std::uint8_t { initial = 0, handshake = 1, application = 2 };
inline constexpr std::size_t level_count = 3;

enum class cipher_suite : std::uint16_t {
  aes128_gcm_sha256 = 0x1301,
  aes256_gcm_sha384 = 0x1302,
  chacha20_poly1305_sha256 = 0x1303,
};

enum class role : std::uint8_t { client, server };

class connection_id {
public:
  constexpr connection_id() noexcept = default;
  constexpr explicit connection_id(std::span<const std::byte> b) noexcept {
    len_ = static_cast<std::uint8_t>(b.size() < max_cid_length ? b.size() : max_cid_length);
    std::copy_n(b.begin(), len_, bytes_.begin());
  }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return len_; }
  [[nodiscard]] constexpr bool empty() const noexcept { return len_ == 0; }
  [[nodiscard]] constexpr std::span<const std::byte> bytes() const noexcept {
    return std::span<const std::byte>(bytes_.data(), len_);
  }
  [[nodiscard]] constexpr std::span<std::byte> data() noexcept {
    return std::span<std::byte>(bytes_.data(), len_);
  }
  constexpr void resize(std::size_t n) noexcept {
    len_ = static_cast<std::uint8_t>(n < max_cid_length ? n : max_cid_length);
  }
  friend constexpr bool operator==(const connection_id& a, const connection_id& b) noexcept {
    return a.len_ == b.len_ && std::equal(a.bytes_.begin(), a.bytes_.begin() + a.len_,
                                          b.bytes_.begin());
  }
  friend constexpr bool operator==(const connection_id& a,
                                   std::span<const std::byte> b) noexcept {
    return a.len_ == b.size() && std::equal(b.begin(), b.end(), a.bytes_.begin());
  }

private:
  std::array<std::byte, max_cid_length> bytes_{};
  std::uint8_t len_ = 0;
};

// Where a datagram came from or goes to, as the connection sees it: a host part (any
// address family, up to 16 bytes) and a port. Two addresses with the same host and a
// different port are a NAT rebinding, not a new host (RFC 9000 9.3, 9.4).
struct path_address {
  std::array<std::byte, 16> host{};
  std::uint8_t host_len = 0;
  std::uint16_t port = 0;
  friend constexpr bool operator==(const path_address&, const path_address&) = default;
  [[nodiscard]] constexpr bool same_host(const path_address& o) const noexcept {
    return host_len == o.host_len && host == o.host;
  }
};

// Stream IDs (RFC 9000 2.1): bit 0 is the initiator (0 client, 1 server), bit 1 the
// direction (0 bidirectional, 1 unidirectional).
using stream_id = std::uint64_t;
enum class stream_kind : std::uint8_t { bidi = 0, uni = 1 };
constexpr bool is_server_initiated(stream_id id) noexcept { return (id & 1) != 0; }
constexpr bool is_uni(stream_id id) noexcept { return (id & 2) != 0; }
constexpr bool is_local(stream_id id, role r) noexcept {
  return is_server_initiated(id) == (r == role::server);
}
constexpr stream_id first_stream(role initiator, stream_kind k) noexcept {
  return (initiator == role::server ? 1u : 0u) | (k == stream_kind::uni ? 2u : 0u);
}
// The stream count index (0 for the first stream of its type).
constexpr std::uint64_t stream_index(stream_id id) noexcept { return id >> 2; }
inline constexpr std::uint64_t max_streams_limit = std::uint64_t{1} << 60;

} // namespace vtr::quic
