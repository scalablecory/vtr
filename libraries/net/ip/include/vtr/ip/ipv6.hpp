// IPv6 (RFC 8200): the fixed header, the extension header chain a host processes, the
// upper-layer pseudo-header checksum, and the fragment header. Codecs only: reassembly,
// neighbor discovery and routing are the netstack's (decision 0043). ICMPv6, neighbor
// discovery and MLD messages are in icmp6.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv4.hpp>

namespace vtr::ip::v6 {

inline constexpr std::size_t header_size = 40;
// Every link carries at least this (RFC 8200 5): no fragmentation below it.
inline constexpr std::uint16_t minimum_mtu = 1280;

// Next header values a host meets (IANA "Assigned Internet Protocol Numbers").
namespace next {
inline constexpr std::uint8_t hop_by_hop = 0, tcp = 6, udp = 17, routing = 43, fragment = 44,
                              esp = 50, ah = 51, icmp6 = 58, none = 59, destination = 60,
                              mobility = 135, hip = 139, shim6 = 140;
}

struct header {
  std::uint8_t traffic_class = 0; // DSCP and ECN
  std::uint32_t flow_label = 0;   // 20 bits
  std::uint16_t payload_length = 0;
  std::uint8_t next_header = 0;
  std::uint8_t hop_limit = 64;
  io::ipv6_address source{};
  io::ipv6_address destination{};
};

enum class parse_error { truncated, bad_version, bad_length };

struct parsed {
  header h;
  std::span<const std::byte> payload; // trimmed to payload_length (link padding removed)
};

// The fixed header. A payload length of 0 (a jumbogram, RFC 2675) is refused: no link
// here carries one.
inline std::optional<parsed> parse(std::span<const std::byte> p, parse_error* err) noexcept {
  auto fail = [&](parse_error e) -> std::optional<parsed> {
    if (err)
      *err = e;
    return std::nullopt;
  };
  if (p.size() < header_size)
    return fail(parse_error::truncated);
  const std::uint32_t first = load_be32(p.data());
  if ((first >> 28) != 6)
    return fail(parse_error::bad_version);
  header h;
  h.traffic_class = static_cast<std::uint8_t>(first >> 20);
  h.flow_label = first & 0xfffffu;
  h.payload_length = load_be16(p.data() + 4);
  h.next_header = std::to_integer<std::uint8_t>(p[6]);
  h.hop_limit = std::to_integer<std::uint8_t>(p[7]);
  for (int i = 0; i < 16; ++i) {
    h.source.bytes[i] = std::to_integer<std::uint8_t>(p[8 + i]);
    h.destination.bytes[i] = std::to_integer<std::uint8_t>(p[24 + i]);
  }
  if (h.payload_length == 0 && h.next_header != next::none)
    return fail(parse_error::bad_length);
  if (h.payload_length > p.size() - header_size)
    return fail(parse_error::bad_length);
  return parsed{h, p.subspan(header_size, h.payload_length)};
}
// The packet at the start of `bytes`, or why there is none. The header has no checksum of its own,
// so there is nothing to verify. The payload is a view into `bytes`.
inline std::expected<parsed, error> parse(std::span<const std::byte> bytes) noexcept {
  parse_error why{};
  if (const auto got = parse(bytes, &why))
    return *got;
  return std::unexpected(why == parse_error::truncated     ? error::truncated
                         : why == parse_error::bad_version ? error::bad_version
                                                           : error::bad_length);
}

// Whether another machine can have the address `from`, so that an answer to it reaches that
// machine alone: not the unspecified one, a group, the loopback, a mapped IPv4 address
// (RFC 4291 2.5) or `me`. As interface_config::can_answer of IPv4.
[[nodiscard]] constexpr bool can_answer(const io::ipv6_address& from,
                                        const io::ipv6_address& me) noexcept {
  return !from.is_any() && !from.is_multicast() && !from.is_loopback() && !from.is_v4_mapped() &&
         from != me;
}

inline void write_address(std::byte* out, const io::ipv6_address& a) noexcept {
  for (int i = 0; i < 16; ++i)
    out[i] = std::byte{a.bytes[i]};
}
inline io::ipv6_address read_address(const std::byte* in) noexcept {
  io::ipv6_address a;
  for (int i = 0; i < 16; ++i)
    a.bytes[i] = std::to_integer<std::uint8_t>(in[i]);
  return a;
}

inline void write(std::span<std::byte> out, const header& h) noexcept {
  store_be32(out.data(),
             6u << 28 | std::uint32_t{h.traffic_class} << 20 | (h.flow_label & 0xfffffu));
  store_be16(out.data() + 4, h.payload_length);
  out[6] = std::byte{h.next_header};
  out[7] = std::byte{h.hop_limit};
  write_address(out.data() + 8, h.source);
  write_address(out.data() + 24, h.destination);
}

// Upper-layer pseudo-header sum (RFC 8200 8.1): the addresses, the 32-bit upper-layer
// length and the next header value. Unfolded, for checksum_add chains; at most 64 KiB of
// payload is added after it (no jumbograms), so it does not wrap.
inline std::uint32_t pseudo_header_sum(const io::ipv6_address& src, const io::ipv6_address& dst,
                                       std::uint8_t next_header, std::uint32_t length) noexcept {
  std::uint32_t s = 0;
  for (int i = 0; i < 8; ++i)
    s += src.group(i) + dst.group(i);
  return s + (length >> 16) + (length & 0xffff) + next_header;
}
inline std::uint16_t partial_checksum(const io::ipv6_address& src, const io::ipv6_address& dst,
                                      std::uint8_t next_header, std::uint32_t length) noexcept {
  return static_cast<std::uint16_t>(
      ~checksum_fold(pseudo_header_sum(src, dst, next_header, length)));
}

// --- extension headers (RFC 8200 4) ---------------------------------------------------------
inline constexpr std::size_t fragment_header_size = 8;

struct fragment_info {
  std::uint16_t offset = 0; // in 8-byte units
  bool more = false;
  std::uint32_t id = 0;
  // Bytes from the start of the IPv6 payload to the fragment header, and its own next
  // header (the first header of the fragmentable part).
  std::size_t at = 0;
  std::uint8_t next_header = 0;
};

// What the chain walk found. On success `protocol` is the upper layer (or `next::none`)
// and `upper` its bytes. `fragment` is set when a fragment header was met: the walk stops
// there for any fragment but an atomic one (offset 0, no more fragments, RFC 6946), whose
// walk goes on as if it were whole. `router_alert` is set by a hop-by-hop Router Alert
// option (RFC 2711) with value 0, the one MLD messages carry.
struct chain {
  std::uint8_t protocol = 0;
  std::span<const std::byte> upper;
  std::optional<fragment_info> fragment;
  bool router_alert = false;
  // The offset from the IPv6 header of the Next Header field naming `protocol`: the
  // pointer of a parameter problem when the caller does not take that protocol.
  std::uint16_t next_header_field = 6;
};

// Why a packet is refused, as RFC 8200 4 and RFC 4443 3.4 say to report it. `pointer` is
// the offset of the offending byte from the start of the IPv6 header. `icmp` is false
// when the packet is silently discarded (an option of action 01, or of action 11 in a
// packet to a multicast address).
struct chain_error {
  std::uint8_t code = 0; // parameter problem: 0 header field, 1 next header, 2 option
  std::uint32_t pointer = 0;
  bool icmp = true;
  // A header runs past the end of the packet (code 0): in a first fragment, the chain is
  // incomplete (code 3, RFC 7112 5) rather than malformed.
  bool truncated = false;
};

namespace param {
inline constexpr std::uint8_t header_field = 0, unrecognized_next_header = 1,
                              unrecognized_option = 2,
                              incomplete_chain = 3; // a first fragment's (RFC 7112 5)
}

namespace detail {
// Options of a hop-by-hop or destination options header (RFC 8200 4.2). `base` is the
// options area's offset from the IPv6 header, for the error pointer.
inline std::optional<chain_error> walk_options(std::span<const std::byte> o, std::size_t base,
                                               bool to_multicast, bool hop_by_hop,
                                               bool& router_alert) noexcept {
  std::size_t i = 0;
  while (i < o.size()) {
    const auto type = std::to_integer<std::uint8_t>(o[i]);
    if (type == 0) { // Pad1
      ++i;
      continue;
    }
    if (i + 2 > o.size())
      return chain_error{param::header_field, static_cast<std::uint32_t>(base + i)};
    const std::size_t len = std::to_integer<std::uint8_t>(o[i + 1]);
    if (i + 2 + len > o.size())
      return chain_error{param::header_field, static_cast<std::uint32_t>(base + i + 1)};
    if (type == 1) {                                  // PadN
    } else if (hop_by_hop && type == 5 && len == 2) { // Router Alert
      router_alert |= load_be16(o.data() + i + 2) == 0;
    } else {
      switch (type >> 6) {
      case 0: // skip
        break;
      case 1: // discard silently
        return chain_error{param::unrecognized_option, static_cast<std::uint32_t>(base + i), false};
      case 2: // discard, report
        return chain_error{param::unrecognized_option, static_cast<std::uint32_t>(base + i)};
      default: // discard, report unless to a multicast address
        return chain_error{param::unrecognized_option, static_cast<std::uint32_t>(base + i),
                           !to_multicast};
      }
    }
    i += 2 + len;
  }
  return std::nullopt;
}
} // namespace detail

// Walks the extension headers after the fixed header of `pk` as a host does: hop-by-hop
// options only first; destination options and routing headers with no segments left are
// passed; a routing header with segments left (a host forwards nothing; type 0 is
// deprecated, RFC 5095) and an unrecognized next header are errors; ESP and AH end the
// walk as an upper layer the caller does not support.
inline std::optional<chain> walk(const parsed& pk, chain_error* err) noexcept {
  chain c;
  std::uint8_t nh = pk.h.next_header;
  std::span<const std::byte> p = pk.payload;
  std::size_t at = 0;       // offset in the payload of the header being read
  std::size_t nh_field = 6; // offset from the IPv6 header of the field naming it
  const bool mcast = pk.h.destination.is_multicast();
  auto fail = [&](chain_error e) -> std::optional<chain> {
    if (err)
      *err = e;
    return std::nullopt;
  };
  // A header cut short: its first byte if any of it arrived, else the field naming it.
  auto truncated = [&] {
    return chain_error{param::header_field,
                       static_cast<std::uint32_t>(at < p.size() ? header_size + at : nh_field),
                       true, true};
  };
  // A header whose length field reaches past the packet: the length field is the error.
  auto too_long = [&] {
    return chain_error{param::header_field, static_cast<std::uint32_t>(header_size + at + 1), true,
                       true};
  };
  for (bool first = true;; first = false) {
    switch (nh) {
    case next::hop_by_hop:
      if (!first)
        return fail({param::unrecognized_next_header, static_cast<std::uint32_t>(nh_field)});
      [[fallthrough]];
    case next::destination: {
      if (p.size() - at < 8)
        return fail(truncated());
      const std::size_t len = 8 + 8 * std::size_t{std::to_integer<std::uint8_t>(p[at + 1])};
      if (p.size() - at < len)
        return fail(too_long());
      if (auto e = detail::walk_options(p.subspan(at + 2, len - 2), header_size + at + 2, mcast,
                                        nh == next::hop_by_hop, c.router_alert))
        return fail(*e);
      nh_field = header_size + at;
      nh = std::to_integer<std::uint8_t>(p[at]);
      at += len;
      continue;
    }
    case next::routing: {
      if (p.size() - at < 8)
        return fail(truncated());
      const std::size_t len = 8 + 8 * std::size_t{std::to_integer<std::uint8_t>(p[at + 1])};
      if (p.size() - at < len)
        return fail(too_long());
      if (std::to_integer<std::uint8_t>(p[at + 3]) != 0) // segments left
        return fail({param::header_field, static_cast<std::uint32_t>(header_size + at + 2)});
      nh_field = header_size + at;
      nh = std::to_integer<std::uint8_t>(p[at]);
      at += len;
      continue;
    }
    case next::fragment: {
      if (p.size() - at < fragment_header_size)
        return fail(truncated());
      fragment_info f;
      const std::uint16_t off = load_be16(p.data() + at + 2);
      f.offset = static_cast<std::uint16_t>(off >> 3);
      f.more = off & 1u;
      f.id = load_be32(p.data() + at + 4);
      f.at = at;
      f.next_header = std::to_integer<std::uint8_t>(p[at]);
      c.fragment = f;
      if (f.offset != 0 || f.more) { // a real fragment: the caller reassembles
        c.protocol = next::fragment;
        c.upper = p.subspan(at + fragment_header_size);
        return c;
      }
      nh_field = header_size + at;
      nh = f.next_header;
      at += fragment_header_size;
      continue;
    }
    case next::tcp:
    case next::udp:
    case next::icmp6:
    case next::none:
    case next::esp:
    case next::ah:
      c.protocol = nh;
      c.upper = p.subspan(at);
      c.next_header_field = static_cast<std::uint16_t>(nh_field);
      return c;
    default:
      return fail({param::unrecognized_next_header, static_cast<std::uint32_t>(nh_field)});
    }
  }
}

// Writes a fragment header (RFC 8200 4.5): `offset` in 8-byte units.
inline void write_fragment_header(std::span<std::byte> out, std::uint8_t next_header,
                                  std::uint16_t offset, bool more, std::uint32_t id) noexcept {
  out[0] = std::byte{next_header};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, static_cast<std::uint16_t>(offset << 3 | (more ? 1 : 0)));
  store_be32(out.data() + 4, id);
}

// A hop-by-hop header holding only Router Alert (value 0, MLD) and two bytes of padding:
// 8 bytes, before an upper layer `next_header`.
inline constexpr std::size_t router_alert_header_size = 8;
inline void write_router_alert_header(std::span<std::byte> out, std::uint8_t next_header) noexcept {
  out[0] = std::byte{next_header};
  out[1] = std::byte{0};
  out[2] = std::byte{5}; // Router Alert
  out[3] = std::byte{2};
  out[4] = out[5] = std::byte{0};
  out[6] = std::byte{1}; // PadN, no data
  out[7] = std::byte{0};
}

} // namespace vtr::ip::v6
