// knows_frame (vtr/net/known_frame.hpp). Linked only by a composition with several stacks on one
// address.
#include <cstdint>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/net/known_frame.hpp>

namespace vtr::net {

using namespace internal;

// The stack's friend: its tables, read as its input reads them.
struct frame_finder {
  using bytes = std::span<const std::byte>;
  stack& on;

  [[nodiscard]] bool datagram4(const ip::parsed& pk) const noexcept {
    if (pk.h.is_fragment())
      return true; // reassembled where it is, or nowhere
    const bytes upper = pk.payload;
    if (pk.h.protocol == ip::proto::tcp) {
      const auto s = tcp::parse(upper, {}, {}, false);
      if (!s)
        return true;
      const io::ipv4_endpoint local{pk.h.destination, s->destination_port};
      const io::ipv4_endpoint remote{pk.h.source, s->source_port};
      if (connection4(local, remote, false))
        return true;
      return listens(*s, false, [&] {
        return on.check_cookie(local, remote, s->sequence - 1, s->acknowledgment - 1).has_value();
      });
    }
    if (pk.h.protocol == ip::proto::udp)
      return upper.size() < 4 || on.find_udp(load_be16(upper.data() + 2),
                                             {pk.h.source, load_be16(upper.data())}) != nullptr;
    if (pk.h.protocol != ip::proto::icmp)
      return true;
    const auto e = ip::icmp::parse_error(upper, pk.h.source);
    if (!e)
      return true;
    const std::uint16_t ours = load_be16(e->transport.data());
    const io::ipv4_endpoint theirs{e->original_destination, load_be16(e->transport.data() + 2)};
    if (e->protocol == ip::proto::tcp)
      return connection4({e->original_source, ours}, theirs, true);
    return e->protocol != ip::proto::udp || on.find_udp(ours, theirs) != nullptr;
  }

  [[nodiscard]] bool datagram6(const ip::v6::parsed& pk) const noexcept {
    const auto c = ip::v6::walk(pk, nullptr);
    if (!c || (c->fragment && (c->fragment->more || c->fragment->offset != 0)))
      return true;
    const bytes upper = c->upper;
    if (c->protocol == ip::v6::next::tcp) {
      const auto s = tcp::parse(upper, {}, {}, false);
      if (!s)
        return true;
      const auto& local = pk.h.destination;
      const auto& remote = pk.h.source;
      if (connection6(local, s->destination_port, remote, s->source_port, false))
        return true;
      return listens(*s, true, [&] {
        const tcp::seq cookie = s->acknowledgment - 1;
        return cookie_fresh(cookie.v, on.clock_.now().ns) &&
               on.make_cookie6(local, s->destination_port, remote, s->source_port, s->sequence - 1,
                               static_cast<std::uint8_t>((cookie.v >> cookie_mss_shift) & 7),
                               cookie.v >> cookie_period_shift) == cookie;
      });
    }
    if (c->protocol == ip::v6::next::udp)
      return upper.size() < 4 || on.find_udp6(load_be16(upper.data() + 2)) != nullptr;
    if (c->protocol != ip::v6::next::icmp6)
      return true;
    const auto e = ip::icmp6::parse_error(upper, pk.h.source);
    if (!e || e->transport.size() < 8)
      return true;
    const std::uint16_t ours = load_be16(e->transport.data());
    if (e->protocol == ip::v6::next::tcp)
      return connection6(e->original_source, ours, e->original_destination,
                         load_be16(e->transport.data() + 2), true);
    return e->protocol != ip::v6::next::udp || on.find_udp6(ours) != nullptr;
  }

private:
  // A stack that has had no connection has no index to look in.
  [[nodiscard]] bool connection4(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                                 bool finished_too) const noexcept {
    return !on.conn_index_.empty() && on.find_conn(local, remote, finished_too) != nullptr;
  }
  [[nodiscard]] bool connection6(const io::ipv6_address& local, std::uint16_t local_port,
                                 const io::ipv6_address& remote, std::uint16_t remote_port,
                                 bool finished_too) const noexcept {
    return !on.conn_index_.empty() &&
           on.find_conn6(local, local_port, remote, remote_port, finished_too) != nullptr;
  }
  // A segment without a connection, for a listener here. `returns_cookie`: an ACK's.
  template <class Cookie>
  [[nodiscard]] bool listens(const tcp::segment& s, bool ipv6,
                             Cookie returns_cookie) const noexcept {
    const std::int32_t at = on.listener_on(s.destination_port);
    if (at < 0 || (ipv6 && !on.listeners_[static_cast<std::size_t>(at)].v6) ||
        s.has(tcp::flag::rst))
      return false;
    if (s.has(tcp::flag::syn))
      return !s.has(tcp::flag::ack);
    return on.cfg_.syn_cookies && s.has(tcp::flag::ack) && returns_cookie();
  }
};

bool knows_frame(stack& on, std::span<const std::byte> frame) noexcept {
  const auto outer = ethernet::parse(frame);
  if (!outer)
    return true;
  const auto inner = frame.subspan(ethernet::header_size);
  if (outer->type == ethernet::type_ipv4) {
    const auto pk = ip::parse(inner, false);
    return !pk || frame_finder{on}.datagram4(*pk);
  }
  if (outer->type == ethernet::type_ipv6) {
    const auto pk = ip::v6::parse(inner, nullptr);
    return !pk || frame_finder{on}.datagram6(*pk);
  }
  return true;
}

} // namespace vtr::net
