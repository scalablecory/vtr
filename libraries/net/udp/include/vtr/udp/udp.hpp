// UDP (RFC 768) codec with pseudo-header checksums.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vtr/ip/ipv4.hpp>

namespace vtr::udp {

inline constexpr std::size_t header_size = 8;

struct header {
  std::uint16_t source_port = 0;
  std::uint16_t destination_port = 0;
  std::uint16_t length = 0;
};

struct parsed {
  header h;
  std::span<const std::byte> payload;
};

// `segment` is the IP payload. A zero checksum means "not computed" and is accepted.
inline std::optional<parsed> parse(std::span<const std::byte> segment, io::ipv4_address src,
                                   io::ipv4_address dst, bool verify_checksum) noexcept {
  if (segment.size() < header_size)
    return std::nullopt;
  header h{load_be16(segment.data()), load_be16(segment.data() + 2), load_be16(segment.data() + 4)};
  if (h.length < header_size || h.length > segment.size())
    return std::nullopt;
  const auto stored = load_be16(segment.data() + 6);
  if (verify_checksum && stored != 0) {
    auto sum = ip::pseudo_header_sum(src, dst, ip::proto::udp, h.length);
    if (ip::checksum_fold(ip::checksum_add(sum, segment.first(h.length))) != 0)
      return std::nullopt;
  }
  return parsed{h, segment.subspan(header_size, h.length - header_size)};
}

// Writes the header over the first 8 bytes of `segment` (whose payload is already in
// place) and computes the checksum (with `offload`, only the pseudo-header sum, for a
// device that completes it).
inline void finish(std::span<std::byte> segment, std::uint16_t src_port, std::uint16_t dst_port,
                   io::ipv4_address src, io::ipv4_address dst, bool offload = false) noexcept {
  const auto len = static_cast<std::uint16_t>(segment.size());
  store_be16(segment.data(), src_port);
  store_be16(segment.data() + 2, dst_port);
  store_be16(segment.data() + 4, len);
  store_be16(segment.data() + 6, 0);
  if (offload) {
    store_be16(segment.data() + 6, ip::partial_checksum(src, dst, ip::proto::udp, len));
    return;
  }
  auto c = ip::checksum_fold(
      ip::checksum_add(ip::pseudo_header_sum(src, dst, ip::proto::udp, len), segment));
  store_be16(segment.data() + 6, c == 0 ? 0xffff : c);
}

// Writes the 8-byte header for a `payload` kept apart from it (a datagram sent in
// fragments), its checksum over both.
inline void write_header(std::span<std::byte> header, std::uint16_t src_port,
                         std::uint16_t dst_port, io::ipv4_address src, io::ipv4_address dst,
                         std::span<const std::byte> payload) noexcept {
  const auto len = static_cast<std::uint16_t>(header_size + payload.size());
  store_be16(header.data(), src_port);
  store_be16(header.data() + 2, dst_port);
  store_be16(header.data() + 4, len);
  store_be16(header.data() + 6, 0);
  const std::uint32_t sum = ip::checksum_add(ip::pseudo_header_sum(src, dst, ip::proto::udp, len),
                                             header.first(header_size));
  const auto c = ip::checksum_fold(ip::checksum_add(sum, payload));
  store_be16(header.data() + 6, c == 0 ? 0xffff : c);
}

} // namespace vtr::udp
