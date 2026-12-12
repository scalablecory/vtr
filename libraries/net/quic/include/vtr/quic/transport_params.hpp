// Transport parameters (RFC 9000 7.4, 18): the encoding carried in TLS's
// quic_transport_parameters extension (0x39), with every validity rule of 18.2.
//
// decode checks: each value's length against its encoding, duplicates of the defined
// parameters, the ranges (max_udp_payload_size >= 1200, ack_delay_exponent <= 20,
// max_ack_delay < 2^14, active_connection_id_limit >= 2, stream counts <= 2^60), the
// connection ID lengths, and the server-only parameters sent by a client. Unknown
// parameters (and the reserved ones of 18.1) are skipped; a duplicate unknown parameter
// is not detected (it is not remembered). What the parameters must say about the
// connection IDs of the handshake (7.3) is the connection's check.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

enum class tp_id : std::uint8_t {
  original_destination_connection_id = 0x00,
  max_idle_timeout = 0x01,
  stateless_reset_token = 0x02,
  max_udp_payload_size = 0x03,
  initial_max_data = 0x04,
  initial_max_stream_data_bidi_local = 0x05,
  initial_max_stream_data_bidi_remote = 0x06,
  initial_max_stream_data_uni = 0x07,
  initial_max_streams_bidi = 0x08,
  initial_max_streams_uni = 0x09,
  ack_delay_exponent = 0x0a,
  max_ack_delay = 0x0b,
  disable_active_migration = 0x0c,
  preferred_address = 0x0d,
  active_connection_id_limit = 0x0e,
  initial_source_connection_id = 0x0f,
  retry_source_connection_id = 0x10,
};

struct transport_parameters {
  bool has_original_dcid = false;
  connection_id original_dcid;
  std::uint64_t max_idle_timeout_ms = 0; // 0: none
  bool has_reset_token = false;
  std::array<std::byte, reset_token_size> reset_token{};
  std::uint64_t max_udp_payload_size = 65527;
  std::uint64_t initial_max_data = 0;
  std::uint64_t initial_max_stream_data_bidi_local = 0;
  std::uint64_t initial_max_stream_data_bidi_remote = 0;
  std::uint64_t initial_max_stream_data_uni = 0;
  std::uint64_t initial_max_streams_bidi = 0;
  std::uint64_t initial_max_streams_uni = 0;
  std::uint64_t ack_delay_exponent = 3;
  std::uint64_t max_ack_delay_ms = 25;
  bool disable_active_migration = false;
  bool has_preferred_address = false; // validated, not used (RFC 9000 9.6 makes it optional)
  std::uint64_t active_connection_id_limit = 2;
  bool has_initial_scid = false;
  connection_id initial_scid;
  bool has_retry_scid = false;
  connection_id retry_scid;
};

// Encodes `p` as sent by `sender` (the server-only parameters only for a server). The
// defaults of 18.2 are not written. Returns the size, 0 when `out` is too small.
[[nodiscard]] std::size_t encode_transport_parameters(const transport_parameters& p,
                                                      role sender,
                                                      std::span<std::byte> out) noexcept;

// Decodes parameters sent by `sender`; no_error, or transport_parameter_error.
[[nodiscard]] transport_error decode_transport_parameters(std::span<const std::byte> in,
                                                          role sender,
                                                          transport_parameters& out) noexcept;

} // namespace vtr::quic
