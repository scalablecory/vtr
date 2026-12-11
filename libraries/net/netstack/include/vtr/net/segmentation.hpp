// Software TCP segmentation and checksum completion: what a device with segmentation and
// checksum offload does to a frame (io::segmenting_packet_device). The simulated devices
// use it to stand in for a NIC, and tests use it as the reference; a device whose own
// offload is missing could use it as the fallback.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/ip/ipv4.hpp>

namespace vtr::net {

namespace segmentation_detail {
inline constexpr std::size_t eth = 14;
// Where the IP and TCP headers of `f` are, or false: not an IPv4 or IPv6 TCP frame whose
// headers fit (IPv4 options allowed; no IPv6 extension headers; no IPv4 fragment).
struct layout {
  bool v6 = false;
  std::size_t ip = eth, tcp = 0, payload = 0; // offsets in the frame
};
inline bool find_layout(std::span<const std::byte> f, layout& l) noexcept {
  if (f.size() < eth + 20)
    return false;
  const std::uint16_t type = load_be16(f.data() + 12);
  if (type == 0x0800) {
    const auto vihl = std::to_integer<std::uint8_t>(f[eth]);
    const std::size_t ihl = std::size_t{vihl & 0xfu} * 4;
    if ((vihl >> 4) != 4 || ihl < 20 || f.size() < eth + ihl + 20 ||
        std::to_integer<std::uint8_t>(f[eth + 9]) != 6 ||
        (load_be16(f.data() + eth + 6) & 0x3fff) != 0) // MF or an offset: a fragment
      return false;
    l.tcp = eth + ihl;
  } else if (type == 0x86dd) {
    if (f.size() < eth + 40 + 20 || (std::to_integer<std::uint8_t>(f[eth]) >> 4) != 6 ||
        std::to_integer<std::uint8_t>(f[eth + 6]) != 6)
      return false;
    l.v6 = true;
    l.tcp = eth + 40;
  } else {
    return false;
  }
  const std::size_t thl = std::size_t{std::to_integer<std::uint8_t>(f[l.tcp + 12])} / 16 * 4;
  if (thl < 20 || f.size() < l.tcp + thl)
    return false;
  l.payload = l.tcp + thl;
  return true;
}
// The TCP checksum of the segment at `l.tcp` (its field zeroed first), over the pseudo-header.
inline void seal(std::span<std::byte> f, const layout& l) noexcept {
  const std::size_t len = f.size() - l.tcp;
  store_be16(f.data() + l.tcp + 16, 0);
  const std::size_t alen = l.v6 ? 16 : 4;
  const std::size_t src = l.v6 ? l.ip + 8 : l.ip + 12;
  std::uint32_t s = ip::checksum_add(0, f.subspan(src, 2 * alen)); // source, then destination
  s += 6u + static_cast<std::uint32_t>(len >> 16) + static_cast<std::uint32_t>(len & 0xffff);
  store_be16(f.data() + l.tcp + 16, ip::checksum_fold(ip::checksum_add(s, f.subspan(l.tcp))));
}
} // namespace segmentation_detail

// Whether the TCP checksum field of `frame` holds what transmit checksum offload asks for:
// the pseudo-header sum over the whole segment's length, folded (not complemented, as
// ip::partial_checksum writes it). A NIC that completes checksums relies on it.
inline bool partial_checksum_ok(std::span<const std::byte> frame) noexcept {
  using namespace segmentation_detail;
  layout l;
  if (!find_layout(frame, l))
    return false;
  const std::size_t len = frame.size() - l.tcp;
  const std::size_t alen = l.v6 ? 16 : 4;
  const std::size_t src = l.v6 ? l.ip + 8 : l.ip + 12;
  std::uint32_t s = ip::checksum_add(0, frame.subspan(src, 2 * alen));
  s += 6u + static_cast<std::uint32_t>(len >> 16) + static_cast<std::uint32_t>(len & 0xffff);
  return load_be16(frame.data() + l.tcp + 16) == static_cast<std::uint16_t>(~ip::checksum_fold(s));
}

// Cuts `frame`, an Ethernet frame with an IPv4 or IPv6 TCP segment, into frames of at most
// `segment_size` payload bytes, calling `emit(std::span<const std::byte>)` with each, built
// in `scratch`: the headers copied with the sequence number advanced, FIN and PSH kept on
// the last piece only and CWR on the first only, the IP length (and the IPv4
// identification, plus one a piece) and the IPv4 header and TCP checksums rewritten. A
// frame whose payload fits one piece is emitted the same way (checksum completed).
// False, emitting nothing, for a frame that is not such a segment, a `segment_size` of 0,
// or a `scratch` smaller than the headers plus one piece.
template <class Emit>
bool segment_tcp_frame(std::span<const std::byte> frame, std::uint32_t segment_size,
                       std::span<std::byte> scratch, Emit&& emit) noexcept {
  using namespace segmentation_detail;
  layout l;
  if (segment_size == 0 || !find_layout(frame, l) || scratch.size() < l.payload + segment_size)
    return false;
  const std::size_t total = frame.size() - l.payload;
  const std::uint32_t seq = load_be32(frame.data() + l.tcp + 4);
  const auto flags = std::to_integer<std::uint8_t>(frame[l.tcp + 13]);
  const std::uint16_t id = l.v6 ? 0 : load_be16(frame.data() + l.ip + 4);
  std::size_t off = 0;
  for (std::uint16_t k = 0;; ++k) {
    const std::size_t n = total - off < segment_size ? total - off : segment_size;
    const bool last = off + n == total;
    std::memcpy(scratch.data(), frame.data(), l.payload);
    std::memcpy(scratch.data() + l.payload, frame.data() + l.payload + off, n);
    auto p = scratch.first(l.payload + n);
    store_be32(p.data() + l.tcp + 4, seq + static_cast<std::uint32_t>(off));
    std::uint8_t fl = flags;
    if (!last)
      fl = static_cast<std::uint8_t>(fl & ~(0x01 | 0x08)); // FIN, PSH
    if (k != 0)
      fl = static_cast<std::uint8_t>(fl & ~0x80); // CWR
    p[l.tcp + 13] = std::byte{fl};
    if (l.v6) {
      store_be16(p.data() + l.ip + 4, static_cast<std::uint16_t>(p.size() - l.ip - 40));
    } else {
      store_be16(p.data() + l.ip + 2, static_cast<std::uint16_t>(p.size() - l.ip));
      store_be16(p.data() + l.ip + 4, static_cast<std::uint16_t>(id + k));
      store_be16(p.data() + l.ip + 10, 0);
      store_be16(p.data() + l.ip + 10, ip::checksum(p.subspan(l.ip, l.tcp - l.ip)));
    }
    seal(p, l);
    emit(std::span<const std::byte>(p));
    off += n;
    if (last)
      return true;
  }
}

// Completes a checksum the stack left partial (transmit checksum offload: the field holds
// the pseudo-header sum) in an IPv4 TCP or UDP frame, or an IPv6 TCP frame, by computing
// it whole. Other frames are left alone (their checksums are complete). True if changed.
inline bool complete_checksum(std::span<std::byte> f) noexcept {
  using namespace segmentation_detail;
  layout l;
  if (find_layout(f, l)) {
    seal(f, l);
    return true;
  }
  // IPv4 UDP.
  if (f.size() < eth + 28 || load_be16(f.data() + 12) != 0x0800 ||
      std::to_integer<std::uint8_t>(f[eth + 9]) != 17 || (load_be16(f.data() + eth + 6) & 0x3fff))
    return false;
  const std::size_t ihl = std::size_t{std::to_integer<std::uint8_t>(f[eth]) & 0xfu} * 4;
  if (ihl < 20 || f.size() < eth + ihl + 8)
    return false;
  const std::size_t u = eth + ihl, len = f.size() - u;
  store_be16(f.data() + u + 6, 0);
  std::uint32_t s = ip::checksum_add(0, f.subspan(eth + 12, 8));
  s += 17u + static_cast<std::uint32_t>(len);
  std::uint16_t c = ip::checksum_fold(ip::checksum_add(s, f.subspan(u)));
  store_be16(f.data() + u + 6, c == 0 ? 0xffff : c); // RFC 768: 0 means none
  return true;
}

} // namespace vtr::net
