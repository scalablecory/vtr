// UDP over IPv6 (decision 0043): input to dual-stack sockets and `udp6_socket`. A v6
// socket is a UDP slot flagged v6; it takes IPv4 datagrams too (reported with mapped
// addresses). A queued IPv6 datagram's addresses are kept in its lease's headroom, where
// its headers were, so the queue entry does not grow. Reached only from the IPv6 input
// hook or a udp6_socket, so a stack without IPv6 links none of it.
#include <cstring>
#include <vtr/ip/icmp6.hpp>
#include <vtr/net/detail/stack_internal.hpp>
#include <vtr/udp/udp.hpp>

namespace vtr::net {

using namespace detail;

namespace {
// Source, then destination, stashed just before a queued IPv6 datagram's payload.
constexpr std::uint32_t stash_size = 32;
} // namespace

udp6_socket stack::udp6_bind(std::uint16_t port) {
  if (!has_ipv6())
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  auto s = udp_bind(port);
  udp(s.id_)->v6 = true;
  return udp6_socket(std::move(s));
}

stack::udp_slot* stack::find_udp6(std::uint16_t port) noexcept {
  udp_slot* found = nullptr;
  ports_.find(port, [&](port_kind kind, std::uint32_t slot) noexcept {
    if (kind == port_kind::udp && udps_[slot].v6 && udps_[slot].peer == io::ipv4_endpoint{})
      found = &udps_[slot];
    return found != nullptr;
  });
  return found;
}

void stack::on_udp6(vtr::lease& frame, const ip::v6::parsed& pk,
                    std::span<const std::byte> seg) noexcept {
  auto& st = v6v().s->st;
  if (seg.size() < udp::header_size) {
    ++st.bad_udp;
    return;
  }
  const std::uint16_t len = load_be16(seg.data() + 4);
  // RFC 8200 8.1: the checksum is mandatory; a zero one is invalid.
  if (len < udp::header_size || len > seg.size() || load_be16(seg.data() + 6) == 0) {
    ++st.bad_udp;
    return;
  }
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  if (verify &&
      ip::checksum_fold(ip::checksum_add(
          ip::v6::pseudo_header_sum(pk.h.source, pk.h.destination, ip::v6::next::udp, len),
          seg.first(len))) != 0) {
    ++st.bad_udp;
    return;
  }
  const std::uint16_t sport = load_be16(seg.data()), dport = load_be16(seg.data() + 2);
  udp_slot* sp = find_udp6(dport);
  if (!sp) {
    ++st.udp_no_port;
    if (other_share(dport)) // another core's ephemeral port (flow steering): not unreachable
      return;
    // RFC 4443 3.1: port unreachable, for unicast destinations only.
    send_icmp6_error(ip::icmp6::type::dest_unreachable, ip::icmp6::unreachable::port, 0, pk);
    return;
  }
  auto& s = *sp;
  if (s.count == udp_queue) {
    ++stats_.udp_queue_drops;
    return;
  }
  const auto payload = seg.subspan(udp::header_size, len - udp::header_size);
  auto& q = s.queue[(s.head + s.count) % udp_queue];
  const auto start = static_cast<std::uint32_t>(payload.data() - frame.bytes().data());
  q.frame = std::move(frame);
  q.frame.trim_front(start);
  q.frame.trim_back(q.frame.size() - static_cast<std::uint32_t>(payload.size()));
  // The headers before the payload (at least 40 + 8 bytes) hold the two addresses.
  auto stash = q.frame.prepend(stash_size);
  ip::v6::write_address(stash.data(), pk.h.source);
  ip::v6::write_address(stash.data() + 16, pk.h.destination);
  q.frame.trim_front(stash_size);
  q.source = {io::ipv4_address{}, sport};
  q.destination = {};
  q.v6 = true;
  ++s.count;
  wake(s.reader);
}

// --- udp6_socket ------------------------------------------------------------------------------
std::optional<udp6_error> udp6_socket::take_error() noexcept {
  stack* s = v4_.s_;
  auto* u = s ? s->udp(v4_.id_) : nullptr;
  if (!u || !u->has_error)
    return std::nullopt;
  u->has_error = false;
  const udp_error& e = u->error;
  udp6_error r{e.type, e.code, true, {}, {}, e.mtu};
  if (!e.destination.address().is_any()) { // an ICMPv4 error, about a datagram to a mapped address
    r.icmp6 = false;
    r.destination = io::ipv6_endpoint(e.destination);
    r.reporter = io::ipv6_address::mapped(e.reporter);
  } else {
    const auto& a = s->v6v().udp_errors[v4_.id_.index];
    r.destination = {a.destination, e.destination.port()};
    r.reporter = a.reporter;
  }
  return r;
}

io::ipv6_endpoint udp6_socket::local_endpoint() const noexcept {
  const auto e = v4_.local_endpoint();
  return e.port() ? io::ipv6_endpoint{io::ipv6_address{}, e.port()} : io::ipv6_endpoint{};
}

udp_socket::send_awaiter udp6_socket::send_to(vtr::lease l, io::ipv6_endpoint to,
                                              io::cancel_token t) noexcept {
  if (to.is_v4())
    return v4_.send_to(std::move(l), to.v4(), t);
  stack* s = v4_.s_;
  auto* u = s ? s->udp(v4_.id_) : nullptr;
  if (!u)
    return {{std::unexpected(io::error::closed), std::move(l)}};
  const io::ipv6_address dst = to.address();
  const std::size_t n = l.size();
  if (dst.is_any() || to.port() == 0)
    return {{std::unexpected(io::error::invalid_argument), std::move(l)}};
  // A datagram larger than the path MTU (the link's, to a group) goes in fragments, unless
  // the socket said not to (as IPV6_DONTFRAG, RFC 3542 11.2); no jumbograms.
  const std::uint16_t mtu = dst.is_multicast() ? s->ipv6_link_mtu() : s->v6_path_mtu(dst);
  const bool fits = ip::v6::header_size + udp::header_size + n <= mtu;
  if ((!fits && u->dont_fragment) || udp::header_size + n > 65535)
    return {{std::unexpected(io::error::message_too_long), std::move(l)}};
  if (!dst.is_multicast() && s->v6_next_hop(dst).is_any())
    return {{std::unexpected(io::error::network_unreachable), std::move(l)}};
  // None while DAD runs, or (off the link) with only a link-local address so far.
  const io::ipv6_address src = s->ipv6_source_for(dst);
  if (src.is_any())
    return {{std::unexpected(io::error::address_unavailable), std::move(l)}};
  const std::uint8_t hop = u->ttl ? u->ttl : dst.is_multicast() ? 1 : s->v6v().s->hop_limit;
  if (!fits) {
    std::byte h[udp::header_size];
    const auto len = static_cast<std::uint16_t>(udp::header_size + n);
    store_be16(h, u->port);
    store_be16(h + 2, to.port());
    store_be16(h + 4, len);
    store_be16(h + 6, 0);
    const auto c = ip::checksum_fold(ip::checksum_add(
        ip::checksum_add(ip::v6::pseudo_header_sum(src, dst, ip::v6::next::udp, len), h),
        l.bytes()));
    store_be16(h + 6, c == 0 ? 0xffff : c);
    if (!s->send_ipv6_fragments(ip::v6::next::udp, src, dst, hop, h, l.bytes(), mtu,
                                s->flow_label6(src, dst, ip::v6::next::udp, u->port, to.port())))
      return {{std::unexpected(io::error::no_buffer_space), std::move(l)}};
    return {{n, std::move(l)}};
  }
  vtr::lease f = s->begin_ipv6(udp::header_size + n);
  if (f.empty())
    return {{std::unexpected(io::error::no_buffer_space), std::move(l)}};
  auto seg = f.append(static_cast<std::uint32_t>(udp::header_size + n));
  std::memcpy(seg.data() + udp::header_size, l.bytes().data(), n);
  const auto len = static_cast<std::uint16_t>(seg.size());
  store_be16(seg.data(), u->port);
  store_be16(seg.data() + 2, to.port());
  store_be16(seg.data() + 4, len);
  store_be16(seg.data() + 6, 0);
  // Computed here even with offload: the devices' offload paths parse IPv4 only.
  const auto c = ip::checksum_fold(
      ip::checksum_add(ip::v6::pseudo_header_sum(src, dst, ip::v6::next::udp, len), seg));
  store_be16(seg.data() + 6, c == 0 ? 0xffff : c);
  s->finish_ipv6(f, ip::v6::next::udp, src, dst, hop, 0,
                 s->flow_label6(src, dst, ip::v6::next::udp, u->port, to.port()));
  (void)s->send_ipv6(std::move(f), dst);
  return {{n, std::move(l)}};
}

udp6_socket::receive_awaiter::~receive_awaiter() { stack::unregister_waiter(w_); }

bool udp6_socket::receive_awaiter::await_ready() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return !u || u->count > 0;
}

bool udp6_socket::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->udp(id_)->reader, h, t_);
}

io::completion<io::datagram_info<io::ipv6_endpoint>> udp6_socket::receive_awaiter::await_resume() {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u || (u->count == 0 && !w_.canceled)) { // closed before or while it waited
    l_.reset();
    io::raise_failure(io::error::closed);
  }
  if (u->count == 0)
    return {std::unexpected(io::error::canceled), std::move(l_)};
  auto& d = u->queue[u->head];
  u->head = static_cast<std::uint8_t>((u->head + 1) % udp_queue);
  --u->count;
  io::datagram_info<io::ipv6_endpoint> info;
  const auto src = d.frame.bytes();
  const auto room = l_.tailroom();
  info.truncated = src.size() > room;
  info.size = info.truncated ? room : src.size();
  std::memcpy(l_.spare().data(), src.data(), info.size);
  l_.commit(static_cast<std::uint32_t>(info.size));
  if (d.v6) {
    auto stash = d.frame.prepend(stash_size);
    info.source = {ip::v6::read_address(stash.data()), d.source.port()};
    info.destination = ip::v6::read_address(stash.data() + 16);
  } else {
    info.source = io::ipv6_endpoint(d.source);
    info.destination = io::ipv6_address::mapped(d.destination);
  }
  d.frame.reset();
  d.v6 = false;
  return {info, std::move(l_)};
}

} // namespace vtr::net
