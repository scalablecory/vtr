// ICMPv6 (RFC 4443), neighbor discovery (RFC 4861, with RDNSS from RFC 8106) and MLDv2
// (RFC 3810) messages: parsing with the validity checks each RFC lists, and building.
// Codecs only (decision 0043): the netstack keeps the caches and timers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ip/ipv6.hpp>

namespace vtr::ip::icmp6 {

namespace type {
inline constexpr std::uint8_t dest_unreachable = 1, packet_too_big = 2, time_exceeded = 3,
                              parameter_problem = 4, echo_request = 128, echo_reply = 129,
                              mld_query = 130, mld_v1_report = 131, mld_v1_done = 132,
                              router_solicitation = 133, router_advertisement = 134,
                              neighbor_solicitation = 135, neighbor_advertisement = 136,
                              redirect = 137, mld_v2_report = 143;
}
// Destination unreachable codes (RFC 4443 3.1).
namespace unreachable {
inline constexpr std::uint8_t no_route = 0, prohibited = 1, beyond_scope = 2, address = 3, port = 4;
}
inline constexpr std::uint8_t hop_limit_exceeded = 0, reassembly_time_exceeded = 1;
inline constexpr std::size_t header_size = 8;
// An error quotes as much of the offending packet as keeps it within the minimum MTU
// (RFC 4443 2.4 (c)).
inline constexpr std::size_t max_error_size = v6::minimum_mtu - v6::header_size - header_size;

[[nodiscard]] constexpr bool is_error(std::uint8_t t) noexcept { return t < 128; }

// The checksum over `msg` (the whole ICMPv6 message, its checksum field included) with the
// pseudo-header: 0 when it is valid.
inline std::uint16_t verify(const io::ipv6_address& src, const io::ipv6_address& dst,
                            std::span<const std::byte> msg) noexcept {
  return checksum_fold(checksum_add(
      v6::pseudo_header_sum(src, dst, v6::next::icmp6, static_cast<std::uint32_t>(msg.size())),
      msg));
}
// Fills in the checksum of `msg`, whose checksum field (bytes 2 and 3) is zero.
inline void seal(const io::ipv6_address& src, const io::ipv6_address& dst,
                 std::span<std::byte> msg) noexcept {
  store_be16(msg.data() + 2, verify(src, dst, msg));
}

// A received error, with the quoted packet's addressing parsed out.
struct error_info {
  std::uint8_t type = 0, code = 0;
  io::ipv6_address reporter{};
  io::ipv6_address original_source{}, original_destination{};
  // The quoted packet's upper layer and at least its first 8 bytes, when the quote reaches
  // them through its extension headers (0 and empty otherwise).
  std::uint8_t protocol = 0;
  std::span<const std::byte> transport{};
  std::uint32_t mtu = 0;     // packet too big
  std::uint32_t pointer = 0; // parameter problem
};

// Parses an error message `d` (ICMPv6 header and quote). nullopt if it is not an error or
// quotes less than an IPv6 header.
inline std::optional<error_info> parse_error(std::span<const std::byte> d,
                                             const io::ipv6_address& reporter) noexcept {
  if (d.size() < header_size + v6::header_size)
    return std::nullopt;
  const auto t = std::to_integer<std::uint8_t>(d[0]);
  if (!is_error(t))
    return std::nullopt;
  error_info e;
  e.type = t;
  e.code = std::to_integer<std::uint8_t>(d[1]);
  e.reporter = reporter;
  const std::uint32_t word = load_be32(d.data() + 4);
  if (t == type::packet_too_big)
    e.mtu = word;
  if (t == type::parameter_problem)
    e.pointer = word;
  const auto q = d.subspan(header_size);
  if ((std::to_integer<std::uint8_t>(q[0]) >> 4) != 6)
    return std::nullopt;
  e.original_source = v6::read_address(q.data() + 8);
  e.original_destination = v6::read_address(q.data() + 24);
  // The quote is cut short, so its payload length may exceed it: walk what is there.
  v6::parsed inner;
  inner.h.next_header = std::to_integer<std::uint8_t>(q[6]);
  inner.h.destination = e.original_destination;
  inner.payload = q.subspan(v6::header_size);
  // A first fragment holds the upper header after its fragment header; a later one does not.
  if (const auto c = v6::walk(inner, nullptr); c && c->upper.size() >= 8) {
    if (c->protocol != v6::next::fragment) {
      e.protocol = c->protocol;
      e.transport = c->upper;
    } else if (c->fragment->offset == 0) {
      e.protocol = c->fragment->next_header;
      e.transport = c->upper;
    }
  }
  return e;
}

// Writes an error header (type, code, the 32-bit word: MTU, pointer or zero) and quotes
// `packet` (from its IPv6 header) up to max_error_size; returns the message length. The
// checksum is left for seal().
inline std::size_t write_error(std::span<std::byte> out, std::uint8_t t, std::uint8_t code,
                               std::uint32_t word, std::span<const std::byte> packet) noexcept {
  const std::size_t quote = packet.size() < max_error_size ? packet.size() : max_error_size;
  out[0] = std::byte{t};
  out[1] = std::byte{code};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, word);
  for (std::size_t i = 0; i < quote; ++i)
    out[header_size + i] = packet[i];
  return header_size + quote;
}

// Echo request and reply (RFC 4443 4): identifier, sequence, data.
inline void write_echo(std::span<std::byte> out, std::uint8_t t, std::uint16_t id,
                       std::uint16_t seq) noexcept {
  out[0] = std::byte{t};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 4, id);
  store_be16(out.data() + 6, seq);
}

// --- neighbor discovery (RFC 4861) ------------------------------------------------------------
namespace nd {
namespace option {
inline constexpr std::uint8_t source_link_layer = 1, target_link_layer = 2, prefix_information = 3,
                              redirected_header = 4, mtu = 5, nonce = 14, rdns_servers = 25,
                              dns_search = 31;
}
inline constexpr std::size_t max_prefixes = 4, max_dns = 3;

struct prefix_info {
  std::uint8_t length = 0;
  bool on_link = false, autonomous = false;
  std::uint32_t valid_lifetime = 0, preferred_lifetime = 0; // seconds; 0xffffffff: forever
  io::ipv6_address prefix{};
};

// Options of any ND message, as far as a host uses them.
struct options {
  std::optional<io::mac_address> source_link_layer, target_link_layer;
  std::optional<std::uint32_t> mtu;
  // A Nonce option of six bytes (RFC 3971 5.3.2, as enhanced DAD sends it, RFC 7527 4.1),
  // big-endian in the low 48 bits; a longer nonce is not one this host sent.
  std::optional<std::uint64_t> nonce;
  prefix_info prefixes[max_prefixes]{};
  std::uint8_t prefix_count = 0, prefixes_dropped = 0;
  io::ipv6_address dns[max_dns]{};
  std::uint8_t dns_count = 0;
  std::uint32_t dns_lifetime = 0;
};

// A Prefix Information option's fields (4.6.2), from its first byte (32 bytes).
inline prefix_info read_prefix(const std::byte* b) noexcept {
  prefix_info p;
  p.length = std::to_integer<std::uint8_t>(b[2]);
  const auto flags = std::to_integer<std::uint8_t>(b[3]);
  p.on_link = flags & 0x80;
  p.autonomous = flags & 0x40;
  p.valid_lifetime = load_be32(b + 4);
  p.preferred_lifetime = load_be32(b + 8);
  p.prefix = v6::read_address(b + 16);
  return p;
}

// Calls f(prefix_info) for each Prefix Information option of an options area, all of them
// (not only the max_prefixes `options` keeps); stops at a malformed option, which
// parse_options refuses.
template <class F>
void for_each_prefix(std::span<const std::byte> o, F&& f) noexcept {
  for (std::size_t i = 0; o.size() - i >= 2;) {
    const std::size_t len = 8 * std::size_t{std::to_integer<std::uint8_t>(o[i + 1])};
    if (len == 0 || len > o.size() - i)
      return;
    if (std::to_integer<std::uint8_t>(o[i]) == option::prefix_information && len == 32)
      f(read_prefix(o.data() + i));
    i += len;
  }
}

// Parses the options area. nullopt if an option has length 0 or runs past the end (RFC 4861
// 6.1.1, 7.1.1: the message is then invalid); unknown options are skipped (4.6).
inline std::optional<options> parse_options(std::span<const std::byte> o) noexcept {
  options r;
  std::size_t i = 0;
  while (i < o.size()) {
    if (o.size() - i < 2)
      return std::nullopt;
    const auto t = std::to_integer<std::uint8_t>(o[i]);
    const std::size_t len = 8 * std::size_t{std::to_integer<std::uint8_t>(o[i + 1])};
    if (len == 0 || len > o.size() - i)
      return std::nullopt;
    const std::byte* b = o.data() + i;
    auto mac = [&] {
      io::mac_address m;
      for (int k = 0; k < 6; ++k)
        m.bytes[k] = std::to_integer<std::uint8_t>(b[2 + k]);
      return m;
    };
    switch (t) {
    case option::source_link_layer:
      if (len == 8)
        r.source_link_layer = mac();
      break;
    case option::target_link_layer:
      if (len == 8)
        r.target_link_layer = mac();
      break;
    case option::mtu:
      if (len == 8)
        r.mtu = load_be32(b + 4);
      break;
    case option::nonce:
      if (len == 8)
        r.nonce = std::uint64_t{load_be16(b + 2)} << 32 | load_be32(b + 4);
      break;
    case option::prefix_information:
      if (len == 32) {
        if (r.prefix_count == max_prefixes) {
          ++r.prefixes_dropped;
          break;
        }
        r.prefixes[r.prefix_count++] = read_prefix(b);
      }
      break;
    case option::rdns_servers: // RFC 8106 5.1: length 3 or more, odd
      if (len >= 24 && (len / 8) % 2 == 1) {
        r.dns_lifetime = load_be32(b + 4);
        for (std::size_t k = 8; k + 16 <= len && r.dns_count < max_dns; k += 16)
          r.dns[r.dns_count++] = v6::read_address(b + k);
      }
      break;
    default:
      break;
    }
    i += len;
  }
  return r;
}

struct router_advertisement {
  std::uint8_t hop_limit = 0; // 0: unspecified
  bool managed = false, other = false;
  std::uint16_t router_lifetime = 0;                   // seconds
  std::uint32_t reachable_time = 0, retrans_timer = 0; // milliseconds; 0: unspecified
  options opts;
};
struct neighbor_solicitation {
  io::ipv6_address target{};
  options opts;
};
struct neighbor_advertisement {
  bool router = false, solicited = false, override_flag = false;
  io::ipv6_address target{};
  options opts;
};
struct redirect_message {
  io::ipv6_address target{}, destination{};
  options opts;
};

// The checks common to every ND message (RFC 4861 6.1, 7.1, 8.1): hop limit 255 (it came
// from the link), code 0, a valid checksum and at least `min` bytes.
inline bool valid_nd(const v6::header& h, std::span<const std::byte> msg,
                     std::size_t min) noexcept {
  return h.hop_limit == 255 && msg.size() >= min && std::to_integer<std::uint8_t>(msg[1]) == 0 &&
         verify(h.source, h.destination, msg) == 0;
}

// Router advertisement (6.1.2): from a link-local source, at least 16 bytes.
inline std::optional<router_advertisement> parse_ra(const v6::header& h,
                                                    std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, 16) || !h.source.is_link_local())
    return std::nullopt;
  auto o = parse_options(msg.subspan(16));
  if (!o)
    return std::nullopt;
  router_advertisement ra;
  ra.hop_limit = std::to_integer<std::uint8_t>(msg[4]);
  const auto flags = std::to_integer<std::uint8_t>(msg[5]);
  ra.managed = flags & 0x80;
  ra.other = flags & 0x40;
  ra.router_lifetime = load_be16(msg.data() + 6);
  ra.reachable_time = load_be32(msg.data() + 8);
  ra.retrans_timer = load_be32(msg.data() + 12);
  ra.opts = *o;
  return ra;
}

// Neighbor solicitation (7.1.1): target not multicast; from the unspecified address only to
// a solicited-node group and without a source link-layer address option.
inline std::optional<neighbor_solicitation> parse_ns(const v6::header& h,
                                                     std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, 24))
    return std::nullopt;
  auto o = parse_options(msg.subspan(24));
  if (!o)
    return std::nullopt;
  neighbor_solicitation ns;
  ns.target = v6::read_address(msg.data() + 8);
  if (ns.target.is_multicast())
    return std::nullopt;
  if (h.source.is_any()) {
    const auto group = io::ipv6_address::solicited_node(io::ipv6_address{});
    if (!h.destination.matches(group, 104) || o->source_link_layer)
      return std::nullopt;
  }
  ns.opts = *o;
  return ns;
}

// Neighbor advertisement (7.1.2): target not multicast; to a multicast address, not
// solicited.
inline std::optional<neighbor_advertisement> parse_na(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, 24))
    return std::nullopt;
  auto o = parse_options(msg.subspan(24));
  if (!o)
    return std::nullopt;
  neighbor_advertisement na;
  const auto flags = std::to_integer<std::uint8_t>(msg[4]);
  na.router = flags & 0x80;
  na.solicited = flags & 0x40;
  na.override_flag = flags & 0x20;
  na.target = v6::read_address(msg.data() + 8);
  if (na.target.is_multicast() || (h.destination.is_multicast() && na.solicited))
    return std::nullopt;
  na.opts = *o;
  return na;
}

// Redirect (8.1): from a link-local source, at least 40 bytes, the destination not
// multicast. Whether the source is the current first hop is the caller's check.
inline std::optional<redirect_message> parse_redirect(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, 40) || !h.source.is_link_local())
    return std::nullopt;
  auto o = parse_options(msg.subspan(40));
  if (!o)
    return std::nullopt;
  redirect_message r;
  r.target = v6::read_address(msg.data() + 8);
  r.destination = v6::read_address(msg.data() + 24);
  if (r.destination.is_multicast() || (!r.target.is_link_local() && r.target != r.destination))
    return std::nullopt;
  r.opts = *o;
  return r;
}

// Builders. Each returns the message length; the checksum is left for seal().
inline std::size_t write_link_layer_option(std::byte* out, std::uint8_t t,
                                           const io::mac_address& m) noexcept {
  out[0] = std::byte{t};
  out[1] = std::byte{1};
  for (int k = 0; k < 6; ++k)
    out[2 + k] = std::byte{m.bytes[k]};
  return 8;
}
// A router solicitation, with our link-layer address unless the source is unspecified.
inline std::size_t write_rs(std::span<std::byte> out, const io::mac_address* mac) noexcept {
  out[0] = std::byte{type::router_solicitation};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, 0);
  return 8 + (mac ? write_link_layer_option(out.data() + 8, option::source_link_layer, *mac) : 0);
}
// A neighbor solicitation, with our link-layer address if given, and a six-byte Nonce
// option (the low 48 bits of `nonce`) if given: DAD's (RFC 7527 4.1). 32 bytes at most.
inline std::size_t write_ns(std::span<std::byte> out, const io::ipv6_address& target,
                            const io::mac_address* mac,
                            std::optional<std::uint64_t> nonce = std::nullopt) noexcept {
  out[0] = std::byte{type::neighbor_solicitation};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, 0);
  v6::write_address(out.data() + 8, target);
  std::size_t n = 24;
  if (mac)
    n += write_link_layer_option(out.data() + n, option::source_link_layer, *mac);
  if (nonce) {
    out[n] = std::byte{option::nonce};
    out[n + 1] = std::byte{1};
    store_be16(out.data() + n + 2, static_cast<std::uint16_t>(*nonce >> 32));
    store_be32(out.data() + n + 4, static_cast<std::uint32_t>(*nonce));
    n += 8;
  }
  return n;
}
inline std::size_t write_na(std::span<std::byte> out, const io::ipv6_address& target,
                            bool solicited, bool override_flag,
                            const io::mac_address& mac) noexcept {
  out[0] = std::byte{type::neighbor_advertisement};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  out[4] =
      std::byte{static_cast<std::uint8_t>((solicited ? 0x40 : 0) | (override_flag ? 0x20 : 0))};
  out[5] = out[6] = out[7] = std::byte{0};
  v6::write_address(out.data() + 8, target);
  return 24 + write_link_layer_option(out.data() + 24, option::target_link_layer, mac);
}
} // namespace nd

// --- MLD (RFC 3810, with RFC 2710 queries) ---------------------------------------------------
namespace mld {
inline constexpr io::ipv6_address all_mldv2_routers =
    io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0x16);
// Record types (RFC 3810 5.2.12).
inline constexpr std::uint8_t mode_is_include = 1, mode_is_exclude = 2, change_to_include = 3,
                              change_to_exclude = 4;

struct query {
  io::ipv6_address group{}; // any(): a general query
  std::uint32_t max_response_ms = 0;
  bool v1 = false; // a 24-byte MLDv1 query (RFC 2710)
  // MLDv2 (5.1.8, 5.1.9): the querier's Robustness Variable and Query Interval, 0 when the
  // query gives none; the queried sources (16 bytes each), for a source-specific query.
  std::uint8_t qrv = 0;
  std::uint32_t qqi_s = 0;
  std::span<const std::byte> sources{};
  [[nodiscard]] std::size_t source_count() const noexcept { return sources.size() / 16; }
  [[nodiscard]] io::ipv6_address source(std::size_t i) const noexcept {
    return v6::read_address(sources.data() + 16 * i);
  }
};

// Querier's Query Interval Code to seconds (RFC 3810 5.1.9).
constexpr std::uint32_t qqi_seconds(std::uint8_t code) noexcept {
  if (code < 128)
    return code;
  return static_cast<std::uint32_t>((code & 0x0fu) | 0x10u) << (((code >> 4) & 0x7u) + 3);
}

// Max Response Code to milliseconds (RFC 3810 5.1.3).
constexpr std::uint32_t max_response_ms(std::uint16_t code) noexcept {
  if (code < 32768)
    return code;
  const std::uint32_t mant = code & 0x0fffu, exp = (code >> 12) & 0x7u;
  return (mant | 0x1000u) << (exp + 3);
}

// A query (5.1): from a link-local source, hop limit 1, a valid checksum; 24 bytes (v1) or
// at least 28 (v2). The Router Alert option the packet must also carry (RFC 3810 6.2) is in
// its extension headers: the caller checks it (`v6::chain::router_alert`).
inline std::optional<query> parse_query(const v6::header& h,
                                        std::span<const std::byte> msg) noexcept {
  if (msg.size() < 24 || (msg.size() > 24 && msg.size() < 28) || !h.source.is_link_local() ||
      h.hop_limit != 1 || verify(h.source, h.destination, msg) != 0)
    return std::nullopt;
  query q;
  q.v1 = msg.size() == 24;
  const std::uint16_t code = load_be16(msg.data() + 4);
  q.max_response_ms = q.v1 ? code : max_response_ms(code);
  q.group = v6::read_address(msg.data() + 8);
  if (!q.group.is_any() && !q.group.is_multicast())
    return std::nullopt;
  if (!q.v1) {
    q.qrv = std::to_integer<std::uint8_t>(msg[24]) & 0x7u;
    q.qqi_s = qqi_seconds(std::to_integer<std::uint8_t>(msg[25]));
    const std::size_t n = load_be16(msg.data() + 26);
    if (msg.size() < 28 + 16 * n)
      return std::nullopt; // sources past the end
    if (!q.group.is_any()) // a general query names no sources (5.1.10): any are ignored
      q.sources = msg.subspan(28, 16 * n);
  }
  return q;
}

// An MLDv2 report header for `records` records; each record (20 bytes, no sources) is then
// written with write_record. Returns the header length (8).
inline std::size_t write_report_header(std::span<std::byte> out, std::uint16_t records) noexcept {
  out[0] = std::byte{type::mld_v2_report};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 4, 0);
  store_be16(out.data() + 6, records);
  return 8;
}
inline constexpr std::size_t record_size = 20;
inline std::size_t write_record(std::byte* out, std::uint8_t record_type,
                                const io::ipv6_address& group) noexcept {
  out[0] = std::byte{record_type};
  out[1] = std::byte{0};
  store_be16(out + 2, 0); // no sources
  v6::write_address(out + 4, group);
  return record_size;
}
// A record with `sources`: 20 bytes and 16 per source.
inline std::size_t write_record(std::byte* out, std::uint8_t record_type,
                                const io::ipv6_address& group,
                                std::span<const io::ipv6_address> sources) noexcept {
  const std::size_t n = write_record(out, record_type, group);
  store_be16(out + 2, static_cast<std::uint16_t>(sources.size()));
  for (std::size_t i = 0; i < sources.size(); ++i)
    v6::write_address(out + n + 16 * i, sources[i]);
  return n + 16 * sources.size();
}
} // namespace mld

} // namespace vtr::ip::icmp6
