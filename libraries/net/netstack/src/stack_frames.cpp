// The stack's output side: frames, IPv4 and Ethernet headers, ARP resolution and
// requests, and address configuration and conflict handling (split from stack.cpp).
#include <cstring>
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

// --- frames
// ---------------------------------------------------------------------------------------

vtr::lease stack::new_frame() noexcept {
  vtr::lease l = pool_->try_acquire(frame_headroom);
  if (l.empty() || l.capacity() < max_frame) {
    ++stats_.no_buffer;
    return {};
  }
  return l;
}

vtr::lease stack::new_tcp_frame(bool segmentable, std::size_t headers,
                                std::uint32_t& burst) noexcept {
  burst = 0;
  if (segmentable && tso_pool_ && caps_.tso_max_frame > headers + max_frame) {
    vtr::lease l = tso_pool_->try_acquire(frame_headroom);
    // A frame that holds no more than one segment gives no burst (next_output then sends
    // one segment in it).
    if (!l.empty() && l.capacity() >= max_frame) {
      const std::size_t room = std::min<std::size_t>(l.capacity(), caps_.tso_max_frame);
      burst = static_cast<std::uint32_t>(room - headers);
      return l;
    }
  }
  return new_frame();
}

handover stack::send_frame(vtr::lease f, std::uint32_t segment_size) noexcept {
  if (!card_.fn) {
    ++stats_.tx_dropped;
    return handover::taken; // no device: nothing to wait for
  }
  ++stats_.tx_frames;
  if (segment_size != 0)
    ++stats_.tso_frames;
  const io::result<void> sent = card_.fn(card_.ctx, std::move(f), segment_size);
  if (sent)
    return handover::taken;
  ++stats_.tx_dropped;
  return sent.error() == io::error::no_buffer_space ? handover::full : handover::broken;
}

vtr::lease stack::begin_ipv4(std::size_t payload) noexcept {
  if (ethernet::header_size + ip::header_size + payload > max_frame)
    return {};
  vtr::lease f = new_frame();
  if (f.empty())
    return f;
  f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::header_size));
  return f;
}

void stack::finish_ipv4(vtr::lease& f, std::uint8_t proto, io::ipv4_address src,
                        io::ipv4_address dst, std::uint8_t ttl, std::uint8_t ecn) noexcept {
  ip::header h;
  h.total_length = static_cast<std::uint16_t>(ip::header_size + f.size());
  h.id = ip_id_++;
  h.dont_fragment = true;
  h.ttl = ttl;
  if (proto == ip::proto::udp)
    h.tos = cfg_.tos;
  else if (proto == ip::proto::tcp) // TCP owns the ECN field (RFC 3168 6.1)
    h.tos = static_cast<std::uint8_t>((cfg_.tos & 0xfc) | (ecn & 3));
  h.protocol = proto;
  h.source = src;
  h.destination = dst;
  ip::write(f.prepend(ip::header_size), h);
}

bool stack::send_ipv4_fragments(std::uint8_t proto, io::ipv4_address dst, std::uint8_t ttl,
                                std::uint8_t tos, std::span<const std::byte> head,
                                std::span<const std::byte> body, std::uint16_t mtu) noexcept {
  const std::size_t total = head.size() + body.size();
  // Each fragment's data a multiple of 8 bytes but the last (the MTU is at most a frame's,
  // attach()).
  const std::size_t per = (std::size_t{mtu} - ip::header_size) & ~std::size_t{7};
  const std::size_t pieces = (total + per - 1) / per;
  if (!has_room(pieces)) // a part of it would be of no use to anybody
    return false;
  // To a next hop not yet resolved each fragment waits as a frame of its own: all find a place, or
  // none goes, and the address is asked for, for the next try (as in send_ipv6_fragments).
  const io::ipv4_address hop = next_hop(dst); // the address itself for a broadcast and a group
  const time::instant now = clock_.now();
  if (!hop.is_any() && !is_broadcast(dst) && !dst.is_multicast() && !arp_.lookup(hop, now)) {
    std::size_t free = 0;
    for (const auto& p : pending_)
      free += p.frame.empty() ? 1 : 0;
    if (pieces > free) {
      request_address(hop, now);
      return false;
    }
  }
  const std::uint16_t id = ip_id_++;
  ++stats_.datagrams_fragmented;
  for (std::size_t off = 0; off < total;) {
    const std::size_t n = std::min(per, total - off);
    vtr::lease f = begin_ipv4(n);
    if (f.empty()) {
      ++stats_.fragmentation_failures;
      return false;
    }
    auto out = f.append(static_cast<std::uint32_t>(n));
    for (std::size_t i = 0; i < n;) { // [off, off + n) of head then body
      const std::size_t at = off + i;
      const auto src = at < head.size() ? head.subspan(at) : body.subspan(at - head.size());
      const std::size_t k = std::min(src.size(), n - i);
      std::memcpy(out.data() + i, src.data(), k);
      i += k;
    }
    ip::header h;
    h.total_length = static_cast<std::uint16_t>(ip::header_size + n);
    h.id = id;
    h.more_fragments = off + n < total;
    h.fragment_offset = static_cast<std::uint16_t>(off / 8);
    h.ttl = ttl;
    h.tos = tos;
    h.protocol = proto;
    h.source = cfg_.ip.address;
    h.destination = dst;
    ip::write(f.prepend(ip::header_size), h);
    ++stats_.fragments_sent;
    if (told_no(send_ipv4(std::move(f), dst))) {
      ++stats_.fragmentation_failures;
      return false;
    }
    off += n;
  }
  return true;
}

bool stack::is_broadcast(io::ipv4_address dst) const noexcept {
  return dst.is_broadcast() || (cfg_.ip.configured() && dst == cfg_.ip.subnet_broadcast());
}

// Asks for the hardware address of `hop`, unless that is done already. It may end another
// address's resolution, and the frames that waited for that one are dropped.
void stack::request_address(io::ipv4_address hop, time::instant now) noexcept {
  if (arp_.want_request(hop, now)) {
    ++stats_.arp_requests;
    send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {}, hop);
  }
  drop_orphaned_pending();
  note_deadline(arp_.next_deadline());
}

void stack::drop_orphaned_pending() noexcept {
  for (auto& p : pending_)
    if (!p.frame.empty() && !arp_.known(p.next_hop)) {
      ++stats_.arp_pending_dropped;
      p.frame.reset();
    }
}

handover stack::send_ipv4(vtr::lease f, io::ipv4_address dst, std::uint32_t segment_size) noexcept {
  auto eth = f.prepend(ethernet::header_size);
  ethernet::header h{{}, cfg_.mac, ethernet::type_ipv4};
  const time::instant now = clock_.now();
  if (is_broadcast(dst)) {
    h.destination = io::mac_address::broadcast();
  } else if (dst.is_multicast()) {
    h.destination = io::mac_address::for_ipv4_multicast(dst);
  } else {
    const io::ipv4_address hop = next_hop(dst);
    if (hop.is_any()) {
      ++stats_.tx_dropped;
      return handover::taken;
    }
    if (auto mac = arp_.lookup(hop, now)) {
      h.destination = *mac;
      note_deadline(arp_.next_deadline()); // a stale entry resolves again
    } else {
      if (segment_size != 0) // too large to wait in the queue: the sender takes it back
        return handover::full;
      // Park the frame until resolution completes.
      ethernet::write(eth, h);
      pending_frame* slot = nullptr;
      for (auto& p : pending_)
        if (p.frame.empty()) {
          slot = &p;
          break;
        }
      if (!slot) {
        ++stats_.arp_pending_dropped;
      } else {
        slot->frame = std::move(f);
        slot->next_hop = hop;
      }
      request_address(hop, now);
      // Without a place in the cache the address is not asked for, and the frame is gone again.
      return slot && arp_.known(hop) ? handover::taken : handover::unresolved;
    }
  }
  ethernet::write(eth, h);
  return send_frame(std::move(f), segment_size);
}

void stack::flush_pending(io::ipv4_address hop, std::optional<io::mac_address> mac) noexcept {
  for (auto& p : pending_) {
    if (p.frame.empty() || p.next_hop != hop)
      continue;
    if (!mac) {
      p.next_hop = {}; // failed: marked, so a frame parked while they are reported is not
      continue;
    }
    ethernet::store_mac(p.frame.bytes().data(), *mac);
    send_frame(std::move(p.frame));
  }
  if (mac)
    return;
  // Resolution failed: each datagram that waited draws Destination Unreachable, host
  // unreachable, as RFC 4861 7.2.2 has IPv6's draw address unreachable. The datagrams are
  // ours, so the error goes to their upper layer as a received one would: a soft error for
  // TCP (RFC 9293 MUST-56), take_error for UDP, the end of a ping. A later fragment quotes
  // no transport header and draws nothing, as a router sends errors for first ones only.
  for (auto& p : pending_) {
    if (p.frame.empty() || !p.next_hop.is_any())
      continue;
    ++stats_.arp_pending_dropped;
    const vtr::lease f = std::move(p.frame);
    // The frame is one begin_ipv4 and finish_ipv4 wrote: its header is whole and valid.
    const auto pkt = f.bytes().subspan(ethernet::header_size);
    const std::size_t ihl = (std::to_integer<std::size_t>(pkt[0]) & 0xfu) * 4u;
    if (pkt.size() < ihl + 8 || (load_be16(pkt.data() + 6) & 0x1fffu) != 0)
      continue;
    ip::icmp::error_info e;
    e.type = ip::icmp::dest_unreachable;
    e.code = ip::icmp::host_unreachable;
    e.reporter = cfg_.ip.address;
    e.protocol = std::to_integer<std::uint8_t>(pkt[9]);
    e.original_source = {load_be32(pkt.data() + 12)};
    e.original_destination = {load_be32(pkt.data() + 16)};
    e.transport = pkt.subspan(ihl);
    e.quoted_length = load_be16(pkt.data() + 2);
    on_icmp_error(e);
  }
}

void stack::send_arp(ethernet::arp_op op, io::mac_address dst_mac, io::ipv4_address sender_ip,
                     io::mac_address target_mac, io::ipv4_address target_ip) noexcept {
  vtr::lease f = new_frame();
  if (f.empty())
    return;
  auto b = f.append(60); // minimum frame size, zero padded
  std::memset(b.data(), 0, b.size());
  ethernet::write(b, {dst_mac, cfg_.mac, ethernet::type_arp});
  ethernet::write_arp(b.subspan(ethernet::header_size),
                      {op, cfg_.mac, sender_ip, target_mac, target_ip});
  send_frame(std::move(f));
}

std::size_t stack::set_routes(std::span<const ip::route> r) noexcept {
  const std::size_t keep = std::min(r.size(), routes_.size());
  std::copy_n(r.begin(), keep, routes_.begin());
  route_count_ = keep;
  stats_.routes_dropped += r.size() - keep;
  return keep;
}

io::ipv4_address stack::next_hop(io::ipv4_address dst) const noexcept {
  if (dst.is_broadcast() || dst.is_multicast())
    return dst;
  if (!cfg_.ip.configured()) // no address to send from: the routes are the last one's
    return {};
  if (cfg_.ip.on_link(dst))
    return dst;
  const ip::route* best = nullptr;
  for (const auto& r : routes_.first(route_count_))
    if (r.matches(dst) && (!best || r.prefix_length > best->prefix_length))
      best = &r;
  if (best)
    return best->router.is_any() ? dst : best->router;
  return cfg_.ip.gateway;
}

void stack::set_interface_mtu(std::uint16_t mtu) noexcept {
  const std::uint16_t was = caps_.mtu;
  // Not raised to 576 (review P9A-7): 576 is what every host reassembles (RFC 1122
  // 3.3.3), not the least a link carries (68, RFC 791); a datagram above the link's MTU is
  // lost on it.
  caps_.mtu = mtu == 0 ? device_mtu_ : std::clamp<std::uint16_t>(mtu, 68, device_mtu_);
  if (caps_.mtu != was && hooks_->tcp_path_mtu)
    hooks_->tcp_path_mtu(*this, {}); // every connection
}

void stack::configure(const ip::interface_config& c) noexcept {
  const bool changed = c.address != cfg_.ip.address;
  // Connections end with their address. A replaced one is ours until here, and their resets
  // leave from it (RFC 5227 2.4). One that ended is not used even for that (RFC 2131 4.4.5):
  // without an address the resets have no next hop.
  if (!c.configured())
    cfg_.ip = {};
  if (changed && hooks_->tcp_abort_all)
    hooks_->tcp_abort_all(*this);
  cfg_.ip = c;
  arp_.clear();
  drop_orphaned_pending(); // what waited has the last address, or its gateway
  address_lost_ = false;
  defended_once_ = false;
  announce_at_ = time::instant::max();
  if (c.configured()) { // ARP announcements, ANNOUNCE_NUM (2) of them (RFC 5227 2.3)
    send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), c.address, {}, c.address);
    announce_at_ = clock_.now() + announce_interval;
    // Report memberships again from the new address.
    if (changed && igmp_ && igmp_->readdress)
      igmp_->readdress(*this);
  }
  recompute_deadline();
}

void stack::probe_address(io::ipv4_address a) noexcept {
  if (a != probing_) {
    probing_ = a;
    probe_conflict_ = false;
  }
  send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), io::ipv4_address::any(), {}, a);
}

void stack::end_probe() noexcept {
  probing_ = {};
  probe_conflict_ = false;
}

// RFC 5227 2.4 (b): a second conflict within DEFEND_INTERVAL. Connections are reset first
// (SHOULD), then the address is no longer used (MUST) and the configuring agent told.
void stack::lose_address() noexcept {
  if (hooks_->tcp_abort_all)
    hooks_->tcp_abort_all(*this);
  configure({});
  address_lost_ = true;
  if (lost_hook_)
    lost_hook_(lost_ctx_);
}

} // namespace vtr::net
