// The bodies of icmp6.hpp's parsers and builders (vtr/ip/icmp6.hpp, which declares them
// with their contracts). Part of icmp6.hpp, which includes it at its end; included first,
// it includes icmp6.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/ip/icmp6.hpp> // IWYU pragma: keep

namespace vtr::ip::icmp6 {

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

inline void write_echo(std::span<std::byte> out, std::uint8_t t, std::uint16_t id,
                       std::uint16_t seq) noexcept {
  out[0] = std::byte{t};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 4, id);
  store_be16(out.data() + 6, seq);
}

namespace nd {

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

inline bool valid_nd(const v6::header& h, std::span<const std::byte> msg, std::uint8_t wanted,
                     std::size_t min) noexcept {
  return h.hop_limit == 255 && msg.size() >= min &&
         std::to_integer<std::uint8_t>(msg[0]) == wanted &&
         std::to_integer<std::uint8_t>(msg[1]) == 0 && verify(h.source, h.destination, msg) == 0;
}

inline std::optional<router_advertisement> parse_ra(const v6::header& h,
                                                    std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, type::router_advertisement, 16) || !h.source.is_link_local())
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

inline std::optional<neighbor_solicitation> parse_ns(const v6::header& h,
                                                     std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, type::neighbor_solicitation, 24))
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

inline std::optional<neighbor_advertisement> parse_na(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, type::neighbor_advertisement, 24))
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

inline std::optional<redirect_message> parse_redirect(const v6::header& h,
                                                      std::span<const std::byte> msg) noexcept {
  if (!valid_nd(h, msg, type::redirect, 40) || !h.source.is_link_local())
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

inline std::size_t write_link_layer_option(std::byte* out, std::uint8_t t,
                                           const io::mac_address& m) noexcept {
  out[0] = std::byte{t};
  out[1] = std::byte{1};
  for (int k = 0; k < 6; ++k)
    out[2 + k] = std::byte{m.bytes[k]};
  return 8;
}

inline std::size_t write_rs(std::span<std::byte> out, const io::mac_address* mac) noexcept {
  out[0] = std::byte{type::router_solicitation};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be32(out.data() + 4, 0);
  return 8 + (mac ? write_link_layer_option(out.data() + 8, option::source_link_layer, *mac) : 0);
}

inline std::size_t write_ns(std::span<std::byte> out, const io::ipv6_address& target,
                            const io::mac_address* mac,
                            std::optional<std::uint64_t> nonce) noexcept {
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

namespace mld {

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

inline std::size_t write_report_header(std::span<std::byte> out, std::uint16_t records) noexcept {
  out[0] = std::byte{type::mld_v2_report};
  out[1] = std::byte{0};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 4, 0);
  store_be16(out.data() + 6, records);
  return 8;
}

inline std::size_t write_record(std::byte* out, std::uint8_t record_type,
                                const io::ipv6_address& group) noexcept {
  out[0] = std::byte{record_type};
  out[1] = std::byte{0};
  store_be16(out + 2, 0); // no sources
  v6::write_address(out + 4, group);
  return record_size;
}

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
