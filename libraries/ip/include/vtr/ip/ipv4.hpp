// IPv4 (RFC 791), ICMP echo (RFC 792), IGMPv2 (RFC 2236) codecs and the Internet checksum
// (RFC 1071). Fragments are not reassembled: the stack drops them and counts (policy
// recorded in decision 0019).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>

namespace vtr::ip {

// One's-complement sum over bytes (not folded, not inverted), for incremental use.
inline std::uint32_t checksum_add(std::uint32_t sum, std::span<const std::byte> d) noexcept {
  std::size_t i = 0;
  for (; i + 1 < d.size(); i += 2)
    sum += load_be16(d.data() + i);
  if (i < d.size())
    sum += std::to_integer<std::uint32_t>(d[i]) << 8;
  return sum;
}
inline std::uint16_t checksum_fold(std::uint32_t sum) noexcept {
  while (sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return static_cast<std::uint16_t>(~sum);
}
inline std::uint16_t checksum(std::span<const std::byte> d) noexcept {
  return checksum_fold(checksum_add(0, d));
}
// Pseudo-header sum for TCP and UDP.
inline std::uint32_t pseudo_header_sum(io::ipv4_address src, io::ipv4_address dst,
                                       std::uint8_t protocol, std::uint16_t length) noexcept {
  return (src.value >> 16) + (src.value & 0xffff) + (dst.value >> 16) + (dst.value & 0xffff) +
         protocol + length;
}

inline constexpr std::size_t header_size = 20;
namespace proto {
inline constexpr std::uint8_t icmp = 1, igmp = 2, tcp = 6, udp = 17;
}

struct header {
  std::uint8_t header_length = 20; // bytes
  std::uint8_t tos = 0;
  std::uint16_t total_length = 0;
  std::uint16_t id = 0;
  bool dont_fragment = false;
  bool more_fragments = false;
  std::uint16_t fragment_offset = 0; // in 8-byte units
  std::uint8_t ttl = 64;
  std::uint8_t protocol = 0;
  io::ipv4_address source{};
  io::ipv4_address destination{};
  [[nodiscard]] bool is_fragment() const noexcept { return more_fragments || fragment_offset != 0; }
};

enum class parse_error { truncated, bad_version, bad_header_length, bad_length, bad_checksum };

struct parsed {
  header h;
  std::span<const std::byte> payload; // trimmed to total_length (Ethernet padding removed)
  std::span<const std::byte> options;
};

inline std::optional<parsed> parse(std::span<const std::byte> p, bool verify_checksum,
                                   parse_error* err = nullptr) noexcept {
  auto fail = [&](parse_error e) -> std::optional<parsed> {
    if (err)
      *err = e;
    return std::nullopt;
  };
  if (p.size() < header_size)
    return fail(parse_error::truncated);
  const auto vihl = std::to_integer<std::uint8_t>(p[0]);
  if ((vihl >> 4) != 4)
    return fail(parse_error::bad_version);
  header h;
  h.header_length = static_cast<std::uint8_t>((vihl & 0xf) * 4);
  if (h.header_length < header_size || h.header_length > p.size())
    return fail(parse_error::bad_header_length);
  h.tos = std::to_integer<std::uint8_t>(p[1]);
  h.total_length = load_be16(p.data() + 2);
  if (h.total_length < h.header_length || h.total_length > p.size())
    return fail(parse_error::bad_length);
  h.id = load_be16(p.data() + 4);
  const auto frag = load_be16(p.data() + 6);
  h.dont_fragment = frag & 0x4000;
  h.more_fragments = frag & 0x2000;
  h.fragment_offset = frag & 0x1fff;
  h.ttl = std::to_integer<std::uint8_t>(p[8]);
  h.protocol = std::to_integer<std::uint8_t>(p[9]);
  h.source = {load_be32(p.data() + 12)};
  h.destination = {load_be32(p.data() + 16)};
  if (verify_checksum && checksum(p.first(h.header_length)) != 0)
    return fail(parse_error::bad_checksum);
  return parsed{h, p.subspan(h.header_length, h.total_length - h.header_length),
                p.subspan(header_size, h.header_length - header_size)};
}

// Writes a 20-byte header (no options) with checksum.
inline void write(std::span<std::byte> out, const header& h) noexcept {
  out[0] = std::byte{0x45};
  out[1] = std::byte{h.tos};
  store_be16(out.data() + 2, h.total_length);
  store_be16(out.data() + 4, h.id);
  store_be16(out.data() + 6,
             static_cast<std::uint16_t>((h.dont_fragment ? 0x4000 : 0) |
                                        (h.more_fragments ? 0x2000 : 0) | h.fragment_offset));
  out[8] = std::byte{h.ttl};
  out[9] = std::byte{h.protocol};
  store_be16(out.data() + 10, 0);
  store_be32(out.data() + 12, h.source.value);
  store_be32(out.data() + 16, h.destination.value);
  store_be16(out.data() + 10, checksum(out.first(header_size)));
}

// --- interface addressing ----------------------------------------------------------------
struct interface_config {
  io::ipv4_address address{};
  std::uint8_t prefix_length = 0;
  io::ipv4_address gateway{};
  [[nodiscard]] bool configured() const noexcept { return !address.is_any(); }
  [[nodiscard]] std::uint32_t mask() const noexcept {
    return prefix_length == 0 ? 0 : ~std::uint32_t{0} << (32 - prefix_length);
  }
  [[nodiscard]] bool on_link(io::ipv4_address a) const noexcept {
    return (a.value & mask()) == (address.value & mask());
  }
  [[nodiscard]] io::ipv4_address subnet_broadcast() const noexcept {
    return {address.value | ~mask()};
  }
  // The neighbor to send to for `dst`, or any() if unreachable (no route).
  [[nodiscard]] io::ipv4_address next_hop(io::ipv4_address dst) const noexcept {
    if (dst.is_broadcast() || dst.is_multicast() || on_link(dst))
      return dst;
    return gateway;
  }
};

// --- ICMP ---------------------------------------------------------------------------------
namespace icmp {
inline constexpr std::uint8_t echo_reply = 0, dest_unreachable = 3, echo_request = 8;
inline constexpr std::size_t header_size = 8;
} // namespace icmp

// --- IGMPv2 -------------------------------------------------------------------------------
namespace igmp {
inline constexpr std::uint8_t membership_query = 0x11, v2_report = 0x16, leave = 0x17,
                              v1_report = 0x12;
inline constexpr std::size_t size = 8;
inline void write(std::span<std::byte> out, std::uint8_t type, io::ipv4_address group) noexcept {
  out[0] = std::byte{type};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, group.value);
  store_be16(out.data() + 2, checksum(out.first(size)));
}
} // namespace igmp

} // namespace vtr::ip
