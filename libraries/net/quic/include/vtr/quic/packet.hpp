// Packet headers (RFC 9000 17, RFC 8999 invariants): parsing one packet of a datagram up
// to its protected packet number, packet number encoding and recovery (17.1, A.2, A.3),
// and the packets an endpoint writes without a connection: Version Negotiation (17.2.1),
// Retry (17.2.5) and the stateless reset (10.3).
//
// parse_header reads only the fields header protection leaves in the clear. For a
// version it does not know it reads only the invariant fields (RFC 8999 5.1), with
// connection IDs up to 255 bytes; for version 1 it enforces the version's rules (IDs up to
// 20 bytes, the Initial token, the Length field) and returns where the packet ends, so
// coalesced packets can be walked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/quic/types.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::quic {

enum class packet_type : std::uint8_t {
  initial,
  zero_rtt,
  handshake,
  retry,
  version_negotiation,
  one_rtt,
  unknown_version, // a long header of a version we do not speak: invariants only
};

struct header {
  packet_type type = packet_type::one_rtt;
  std::uint32_t version = 0;
  std::span<const std::byte> dcid, scid;
  std::span<const std::byte> token;    // Initial and Retry
  std::span<const std::byte> versions; // Version Negotiation: the list, 4 bytes each
  std::size_t pn_offset = 0;           // where the protected packet number starts
  std::size_t length = 0;              // this packet's bytes in the datagram
};

enum class header_status : std::uint8_t {
  ok,
  malformed, // truncated, a Length past the datagram, IDs too long for the version
  fixed_bit, // the fixed bit is zero in a version 1 packet (RFC 9000 17.2, 17.3)
};

[[nodiscard]] constexpr bool is_long_header(std::byte first) noexcept {
  return (static_cast<std::uint8_t>(first) & 0x80) != 0;
}

// Parses the packet at the start of `datagram`. Short headers carry no DCID length:
// `short_dcid_len` is the length of the receiver's own connection IDs.
[[nodiscard]] header_status parse_header(std::span<const std::byte> datagram,
                                         std::size_t short_dcid_len, header& h) noexcept;

// The bytes a packet number needs when `largest_acked` (or none: ~0) is the largest
// acknowledged in its space (RFC 9000 17.1, A.2): 1 to 4.
[[nodiscard]] std::size_t packet_number_length(std::uint64_t pn,
                                               std::uint64_t largest_acked) noexcept;
// The full packet number from `truncated` (pn_len bytes), the largest received in the
// space being `largest` (or ~0 for none) (RFC 9000 A.3).
[[nodiscard]] std::uint64_t decode_packet_number(std::uint64_t largest, std::uint64_t truncated,
                                                 std::size_t pn_len) noexcept;

// Version Negotiation (RFC 9000 17.2.1) answering a packet with `dcid` and `scid`: the
// answer swaps them. `versions` are written in order; `random` gives the unused bits of
// the first byte. Returns the size, 0 when `out` is too small.
[[nodiscard]] std::size_t write_version_negotiation(std::span<std::byte> out,
                                                    std::span<const std::byte> dcid,
                                                    std::span<const std::byte> scid,
                                                    std::span<const std::uint32_t> versions,
                                                    std::uint8_t random) noexcept;

// A Retry packet (RFC 9000 17.2.5) with its integrity tag (RFC 9001 5.8). `odcid` is the
// Destination Connection ID of the client's Initial. 0 when `out` is too small.
[[nodiscard]] std::size_t write_retry(std::span<std::byte> out, std::span<const std::byte> dcid,
                                      std::span<const std::byte> scid,
                                      std::span<const std::byte> odcid,
                                      std::span<const std::byte> token,
                                      std::uint8_t random) noexcept;
// Checks a received Retry's tag against the client's original DCID.
[[nodiscard]] bool verify_retry(std::span<const std::byte> packet,
                                std::span<const std::byte> odcid) noexcept;

// A stateless reset (RFC 9000 10.3) of exactly `size` bytes (at least 21): a short header
// first byte, unpredictable bytes from `random` (size - 16 of them are used), then the
// token. 0 when size is under 21 or over out.size().
[[nodiscard]] std::size_t write_stateless_reset(std::span<std::byte> out, std::size_t size,
                                                std::span<const std::byte, reset_token_size> token,
                                                std::span<const std::byte> random) noexcept;

} // namespace vtr::quic
