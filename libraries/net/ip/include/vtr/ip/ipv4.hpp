// IPv4 (RFC 791) and ICMP (RFC 792) codecs and the Internet checksum (RFC 1071); IGMP's are
// in igmp.hpp. Codecs only: fragments are put together in reassembler.hpp, and whole packets
// written in packet.hpp and echo.hpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/detail/checksum.hpp>
#include <vtr/ip/error.hpp> // IWYU pragma: export

namespace vtr::ip {

// One's-complement sum over bytes (not folded, not inverted), for incremental use: chain
// calls by passing the result back in. The 32-bit sum must not wrap: a starting sum below
// 2^31 and at most 64 KiB in all (a pseudo-header and one datagram) is safe. Every piece but the
// last must have an even length (an odd piece's last byte is taken as the high byte of a word, so
// the next piece would be summed one byte out of place). The result is congruent to the sum, not
// equal to any particular representative: fold it (checksum_fold) before comparing. Eight bytes at
// a time (detail/checksum.hpp; the SSE2 version there measured no faster, see the README).
inline std::uint32_t checksum_add(std::uint32_t sum, std::span<const std::byte> d) noexcept {
  return detail::checksum_add_wide(sum, d);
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
// The value a sender stores in a TCP or UDP checksum field when the device completes the
// checksum: the folded pseudo-header sum, not complemented. The device sums from the
// transport header to the end (this field included) and stores the complement.
inline std::uint16_t partial_checksum(io::ipv4_address src, io::ipv4_address dst,
                                      std::uint8_t protocol, std::uint16_t length) noexcept {
  return static_cast<std::uint16_t>(~checksum_fold(pseudo_header_sum(src, dst, protocol, length)));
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
// The packet at the start of `bytes`, or why there is none; `header_sum` says whether to check the
// header's own checksum. Its spans are views into `bytes`.
inline std::expected<parsed, error> parse(std::span<const std::byte> bytes,
                                          verify header_sum) noexcept {
  parse_error why{};
  if (const auto got = parse(bytes, header_sum == verify::yes, &why))
    return *got;
  switch (why) {
  case parse_error::truncated:
    return std::unexpected(error::truncated);
  case parse_error::bad_version:
    return std::unexpected(error::bad_version);
  case parse_error::bad_header_length:
    return std::unexpected(error::bad_header_length);
  case parse_error::bad_length:
    return std::unexpected(error::bad_length);
  case parse_error::bad_checksum:
    break;
  }
  return std::unexpected(error::bad_checksum);
}

// --- options (RFC 791 3.1) ----------------------------------------------------------------
namespace option {
inline constexpr std::uint8_t end = 0, nop = 1, record_route = 7, timestamp = 68, lsrr = 131,
                              ssrr = 137, router_alert = 148;
}
enum class options_verdict : std::uint8_t {
  ok,           // well formed; nothing that changes delivery
  malformed,    // bad length or truncated option: discard the datagram
  source_route, // LSRR or SSRR present: discarded by policy (RFC 7126, decision 0022)
};
// Validates the option area: single-byte EOL and NOP, every other option with a length
// byte >= 2 that fits. Unknown options are skipped (RFC 1122 3.2.1.8: ignore options not
// understood). Nothing after EOL is examined.
inline options_verdict check_options(std::span<const std::byte> o) noexcept {
  bool source_route = false;
  for (std::size_t i = 0; i < o.size();) {
    const auto kind = std::to_integer<std::uint8_t>(o[i]);
    if (kind == option::end)
      break;
    if (kind == option::nop) {
      ++i;
      continue;
    }
    if (i + 1 >= o.size())
      return options_verdict::malformed;
    const auto len = std::to_integer<std::uint8_t>(o[i + 1]);
    if (len < 2 || i + len > o.size())
      return options_verdict::malformed;
    if (kind == option::lsrr || kind == option::ssrr)
      source_route = true;
    i += len;
  }
  return source_route ? options_verdict::source_route : options_verdict::ok;
}

// Writes the header with its checksum: `h.header_length` bytes, 20 or more. Options, if
// any, are placed by the caller after the first 20 bytes before this is called.
inline void write(std::span<std::byte> out, const header& h) noexcept {
  out[0] = std::byte{static_cast<std::uint8_t>(0x40 | (h.header_length / 4))};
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
  store_be16(out.data() + 10, checksum(out.first(h.header_length)));
}

// The Router Alert option (RFC 2113), which IGMP messages carry (RFC 2236 2, RFC 3376 4).
inline constexpr std::size_t router_alert_size = 4;
inline void write_router_alert(std::span<std::byte> out) noexcept {
  out[0] = std::byte{option::router_alert};
  out[1] = std::byte{4};
  out[2] = out[3] = std::byte{0};
}
// Whether an option area carries a Router Alert option (RFC 2113: type 148, length 4); a
// malformed area (check_options) has none past the fault.
inline bool has_router_alert(std::span<const std::byte> options) noexcept {
  for (std::size_t i = 0; i < options.size();) {
    const auto kind = std::to_integer<std::uint8_t>(options[i]);
    if (kind == option::end)
      return false;
    if (kind == option::nop) {
      ++i;
      continue;
    }
    if (i + 1 >= options.size())
      return false;
    const auto len = std::to_integer<std::uint8_t>(options[i + 1]);
    if (len < 2 || i + len > options.size())
      return false;
    if (kind == option::router_alert && len == router_alert_size)
      return true;
    i += len;
  }
  return false;
}

// --- interface addressing ----------------------------------------------------------------
// A static route: destinations whose first `prefix_length` bits match `destination` go to
// `router`, or straight to the destination when `router` is any() (on the link).
struct route {
  io::ipv4_address destination{};
  std::uint8_t prefix_length = 0;
  io::ipv4_address router{};
  [[nodiscard]] std::uint32_t mask() const noexcept {
    return prefix_length == 0 ? 0 : ~std::uint32_t{0} << (32 - prefix_length);
  }
  [[nodiscard]] bool matches(io::ipv4_address a) const noexcept {
    return (a.value & mask()) == (destination.value & mask());
  }
};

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
  // The address that reaches every host of the subnet. A /31 has none (RFC 3021 2.2: both of
  // its addresses are hosts), nor has a /32: there it is 255.255.255.255, a broadcast on
  // every link, so a comparison with it never takes a host for one.
  [[nodiscard]] io::ipv4_address subnet_broadcast() const noexcept {
    return {prefix_length >= 31 ? ~std::uint32_t{0} : address.value | ~mask()};
  }
  // Whether another machine can have the address `from`, so that an answer to it reaches that
  // machine alone: not a broadcast, a group, "this network", a loopback address or our own
  // (RFC 1122 3.2.1.3). Ask before answering a packet: its sender may write any source.
  [[nodiscard]] bool can_answer(io::ipv4_address from) const noexcept {
    const auto first = from.octet(0);
    return first != 0 && first != 127 && first < 224 && from != address &&
           from != subnet_broadcast();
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
inline constexpr std::uint8_t echo_reply = 0, dest_unreachable = 3, source_quench = 4, redirect = 5,
                              echo_request = 8, time_exceeded = 11, parameter_problem = 12;
// Destination unreachable codes (RFC 792, RFC 1122 3.2.2.1).
inline constexpr std::uint8_t net_unreachable = 0, host_unreachable = 1, protocol_unreachable = 2,
                              port_unreachable = 3, fragmentation_needed = 4,
                              source_route_failed = 5;
inline constexpr std::uint8_t reassembly_time_exceeded = 1; // time exceeded code
inline constexpr std::size_t header_size = 8;
// Error messages quote the offending datagram's header and as much of its data as keeps
// the error within 576 bytes (RFC 1812 4.3.2.3; RFC 792 requires at least 8 bytes).
inline constexpr std::size_t max_error_size = 576 - header_size - 20;

[[nodiscard]] constexpr bool is_error(std::uint8_t type) noexcept {
  return type == dest_unreachable || type == source_quench || type == redirect ||
         type == time_exceeded || type == parameter_problem;
}

// Fills in the checksum of `message`, a whole ICMP message whose other bytes are in place, at
// least header_size of them. (icmp6::seal is IPv6's.)
inline void seal(std::span<std::byte> message) noexcept {
  store_be16(message.data() + 2, 0);
  store_be16(message.data() + 2, checksum(message));
}

// A received ICMP error, with the quoted datagram's addressing parsed out.
struct error_info {
  std::uint8_t type = 0, code = 0;
  io::ipv4_address reporter{};        // who sent the error
  io::ipv4_address original_source{}; // the quoted datagram's source (us)
  io::ipv4_address original_destination{};
  std::uint8_t protocol = 0;
  // At least 8 bytes of what followed the quoted IP header: the start of the transport header,
  // unless the quoted packet was a later fragment, whose data begins in the middle.
  std::span<const std::byte> transport{};
  // Fragmentation needed (type 3 code 4): the next-hop MTU (RFC 1191 4; zero from routers
  // older than RFC 1191), and the quoted datagram's total length, for the plateau table.
  std::uint16_t next_hop_mtu = 0;
  std::uint16_t quoted_length = 0;
};

// RFC 1191 7: the next MTU below `length` in the plateau table, for a "fragmentation
// needed" without a next-hop MTU. 68 below the smallest plateau.
constexpr std::uint16_t plateau_below(std::uint16_t length) noexcept {
  constexpr std::uint16_t table[] = {32000, 17914, 8166, 4352, 2002, 1492, 1006, 508, 296, 68};
  for (const std::uint16_t p : table)
    if (p < length)
      return p;
  return 68;
}
// Parses an ICMP error message body `d` (the ICMP header and quote). nullopt if it is not an
// error, is truncated, or quotes less than the IP header plus 8 bytes.
inline std::optional<error_info> parse_error(std::span<const std::byte> d,
                                             io::ipv4_address reporter) noexcept {
  if (d.size() < header_size + 20 + 8)
    return std::nullopt;
  const auto type = std::to_integer<std::uint8_t>(d[0]);
  if (!is_error(type))
    return std::nullopt;
  auto q = d.subspan(header_size);
  const auto vihl = std::to_integer<std::uint8_t>(q[0]);
  const std::size_t ihl = (vihl & 0xfu) * 4u;
  if ((vihl >> 4) != 4 || ihl < 20 || q.size() < ihl + 8)
    return std::nullopt;
  error_info e;
  e.type = type;
  e.code = std::to_integer<std::uint8_t>(d[1]);
  e.reporter = reporter;
  e.protocol = std::to_integer<std::uint8_t>(q[9]);
  e.original_source = {load_be32(q.data() + 12)};
  e.original_destination = {load_be32(q.data() + 16)};
  e.transport = q.subspan(ihl);
  e.quoted_length = load_be16(q.data() + 2);
  if (type == dest_unreachable && e.code == fragmentation_needed)
    e.next_hop_mtu = load_be16(d.data() + 6);
  return e;
}
} // namespace icmp

} // namespace vtr::ip
