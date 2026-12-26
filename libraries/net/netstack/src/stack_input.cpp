// The stack's input side: Ethernet frames, ARP, IPv4 acceptance and options, delivery to
// the protocols, and fragment reassembly (split from stack.cpp).
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

// --- input
// ------------------------------------------------------------------------------------------

void stack::input(vtr::lease frame, bool l4_checksum_ok) noexcept {
  ++stats_.rx_frames;
  rx_retry_backoff_ = detail::rx_retry_delay; // the device works again
  rx_l4_ok_ = l4_checksum_ok;
  auto bytes = frame.bytes();
  auto eh = ethernet::parse(bytes);
  if (!eh) {
    ++stats_.rx_dropped;
    return;
  }
  const bool for_us = eh->destination == cfg_.mac || eh->destination.is_broadcast() ||
                      eh->destination.is_multicast();
  // A group address is never a source (IEEE 802.3 3.2.4).
  if (!for_us || eh->source == cfg_.mac || eh->source.is_multicast()) {
    ++stats_.rx_dropped;
    return;
  }
  auto payload = bytes.subspan(ethernet::header_size);
  if (eh->type == ethernet::type_arp) {
    on_arp(payload);
  } else if (eh->type == ethernet::type_ipv4) {
    on_ipv4(frame, payload, eh->destination.is_multicast());
  } else if (eh->type == ethernet::type_ipv6 && hooks_->v6_input) {
    hooks_->v6_input(*this, frame, payload, eh->destination.is_multicast());
  } else {
    ++stats_.rx_dropped;
  }
  // No scan per frame: every deadline a frame can create lowers next_deadline_ where it is
  // set (set_timer, block_output, the neighbor cache's bound below; IGMP, reassembly and
  // path MTU changes recompute). service_timers() makes it exact again.
  note_deadline(arp_.next_deadline());
}

void stack::on_arp(std::span<const std::byte> p) noexcept {
  auto a = ethernet::parse_arp(p);
  if (!a) {
    ++stats_.rx_dropped;
    return;
  }
  const time::instant now = clock_.now();
  if (!probing_.is_any() && a->sender_ip == probing_ && a->sender_mac != cfg_.mac)
    probe_conflict_ = true;
  if (!probing_.is_any() && a->op == ethernet::arp_op::request && a->target_ip == probing_ &&
      a->sender_ip.is_any() && a->sender_mac != cfg_.mac)
    probe_conflict_ = true; // simultaneous probe (RFC 5227 2.1.1)
  if (!cfg_.ip.configured())
    return;
  if (a->sender_ip == cfg_.ip.address && a->sender_mac != cfg_.mac) {
    // RFC 5227 2.4: someone else claims our address. Policy (b): defend once with an
    // announcement; a second conflict within DEFEND_INTERVAL means we must stop using it.
    ++stats_.address_conflicts;
    if (defended_once_ && now - last_defense_ < defend_interval) {
      lose_address();
    } else {
      defended_once_ = true;
      last_defense_ = now;
      ++stats_.address_defended;
      send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {},
               cfg_.ip.address);
    }
    return; // never learn a mapping for our own address
  }
  const bool to_us = a->target_ip == cfg_.ip.address;
  if (arp_.learn(a->sender_ip, a->sender_mac, now, to_us)) {
    flush_pending(a->sender_ip, a->sender_mac);
    drop_orphaned_pending(); // learning may have evicted a resolution in progress
  }
  if (to_us && a->op == ethernet::arp_op::request) {
    ++stats_.arp_replies;
    send_arp(ethernet::arp_op::reply, a->sender_mac, cfg_.ip.address, a->sender_mac, a->sender_ip);
  }
}

bool stack::accepts(io::ipv4_address dst, bool l2_multicast) const noexcept {
  if (dst.is_broadcast())
    return true;
  if (dst.is_multicast()) {
    if (dst == ip::igmp::all_systems)
      return true;
    for (auto& g : groups_)
      if (g.address == dst && !g.leaving)
        return true;
    return false;
  }
  // The subnet broadcast arrives in a link-layer broadcast (RFC 1122 3.3.6), so it is
  // accepted before link-layer-only broadcasts of unicast datagrams are refused.
  if (cfg_.ip.configured() && dst == cfg_.ip.subnet_broadcast())
    return true;
  if (l2_multicast)
    return false;
  if (!cfg_.ip.configured())
    return true; // DHCP may unicast offers to the address being offered
  return dst == cfg_.ip.address;
}

void stack::on_ipv4(vtr::lease& frame, std::span<const std::byte> p, bool l2_multicast) noexcept {
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated;
  auto pk = ip::parse(p, verify);
  if (!pk) {
    ++stats_.bad_ip;
    return;
  }
  if (!accepts(pk->h.destination, l2_multicast) || pk->h.source.is_multicast() ||
      pk->h.source.is_broadcast()) {
    ++stats_.rx_dropped;
    return;
  }
  switch (ip::check_options(pk->options)) {
  case ip::options_verdict::ok:
    break;
  case ip::options_verdict::malformed:
    ++stats_.bad_options;
    return;
  case ip::options_verdict::source_route:
    ++stats_.source_routed_dropped; // RFC 7126 4.3/4.4, decision 0022
    return;
  }
  if (pk->h.is_fragment()) {
    if (hooks_->reasm_input) {
      hooks_->reasm_input(*this, *pk);
    } else { // no reassembly in this composition
      ++stats_.fragments_received;
      ++stats_.fragments_dropped;
    }
    return;
  }
  deliver(frame, *pk);
}

void stack::deliver(vtr::lease& frame, const ip::parsed& pk) noexcept {
  // A protocol this composition left out (no hook) is an unknown protocol.
  const std::uint8_t p = pk.h.protocol;
  if (p == ip::proto::icmp)
    on_icmp(pk);
  else if (p == ip::proto::udp)
    on_udp(frame, pk);
  else if (p == ip::proto::tcp && hooks_->tcp_input)
    hooks_->tcp_input(*this, pk);
  else if (p == ip::proto::igmp && igmp_) {
    if (igmp_->input) // before the first join there is no state to report
      igmp_->input(*this, pk);
  } else {
    ++stats_.unknown_protocol;
    send_icmp_error(ip::icmp::dest_unreachable, ip::icmp::protocol_unreachable, pk);
  }
}

// --- reassembly (RFC 791 3.2, RFC 1122 3.3.2; policy in decision 0022) -------------------------

void stack::on_fragment(const ip::parsed& pk) noexcept {
  ++stats_.fragments_received;
  rx_l4_ok_ = false; // a device's verdict covers one frame, never a reassembled datagram
  if (!reasm_pool_ || reasm_.empty()) {
    ++stats_.fragments_dropped;
    return;
  }
  const time::instant now = clock_.now();
  // A slot is free (no lease, no deadline), reassembling (a lease), or holding the key of a
  // discarded datagram until its deadline (no lease, a deadline).
  reasm_slot* slot = nullptr;
  for (auto& r : reasm_)
    if (r.deadline != time::instant::max() && r.source == pk.h.source &&
        r.destination == pk.h.destination && r.id == pk.h.id && r.protocol == pk.h.protocol) {
      slot = &r;
      break;
    }
  if (slot && slot->buf.empty()) { // a later fragment of a discarded datagram (decision 0022)
    ++stats_.fragments_dropped;
    return;
  }
  if (!slot) {
    for (auto& r : reasm_)
      if (r.buf.empty() && r.deadline == time::instant::max()) {
        slot = &r;
        break;
      }
    if (!slot) { // every slot busy: evict the datagram that started first
      slot = &reasm_[0];
      for (auto& r : reasm_)
        if (r.deadline < slot->deadline)
          slot = &r;
      ++stats_.reassembly_evictions;
      ++stats_.fragments_dropped;
      slot->buf.reset();
    }
    slot->buf = reasm_pool_->try_acquire();
    if (slot->buf.empty() || slot->buf.capacity() <= ip::header_size) {
      slot->buf.reset();
      slot->deadline = time::instant::max();
      ++stats_.no_buffer;
      ++stats_.fragments_dropped;
      return;
    }
    slot->source = pk.h.source;
    slot->destination = pk.h.destination;
    slot->id = pk.h.id;
    slot->protocol = pk.h.protocol;
    slot->deadline = now + cfg_.reassembly_timeout;
    slot->tracker.reset();
    slot->buf.clear(0);
    (void)slot->buf.append(ip::header_size); // the header slot; payload follows
    recompute_deadline();
  }
  // The active region is the 20-byte header slot at offset 0; the payload area is the rest
  // of the storage.
  const std::size_t cap = slot->buf.capacity() - ip::header_size;
  std::span<std::byte> area{slot->buf.bytes().data() + ip::header_size, cap};
  const auto res = slot->tracker.add(area, std::uint32_t{pk.h.fragment_offset} * 8, pk.payload,
                                     pk.h.more_fragments);
  using R = ip::fragment_tracker::result;
  if (res == R::incomplete)
    return;
  if (res != R::complete) {
    // An overlap discards the whole datagram, as RFC 5722 has IPv6's (decision 0022), and
    // so does any other inconsistency; its key stays until the deadline, so the rest of it
    // is dropped as it comes rather than starting a reassembly of its own.
    if (res == R::overlap)
      ++stats_.reassembly_overlaps;
    ++stats_.fragments_dropped;
    slot->buf.reset();
    return;
  }
  // Complete: write a header in front of the payload and deliver from the lease.
  ++stats_.reassembled;
  vtr::lease d = std::move(slot->buf);
  slot->deadline = time::instant::max();
  const std::uint32_t total = ip::header_size + slot->tracker.payload_length();
  d.clear(0);
  auto all = d.append(total);
  ip::header h;
  h.total_length = static_cast<std::uint16_t>(total);
  h.id = pk.h.id;
  h.ttl = pk.h.ttl;
  h.protocol = pk.h.protocol;
  h.source = pk.h.source;
  h.destination = pk.h.destination;
  ip::write(all, h);
  auto whole = ip::parse(all, false);
  if (whole)
    deliver(d, *whole);
}

void stack::expire_reassembly(time::instant now) noexcept {
  for (auto& r : reasm_) {
    if (now < r.deadline)
      continue;
    if (r.buf.empty()) { // a discarded datagram's key ends; nothing to report
      r.deadline = time::instant::max();
      continue;
    }
    ++stats_.reassembly_timeouts;
    ++stats_.fragments_dropped;
    // RFC 1122 3.3.2: time exceeded (reassembly) to the source if fragment zero arrived;
    // quote the header and the first 8 bytes of what we have.
    if (r.tracker.have_first()) {
      ip::header h;
      h.total_length = static_cast<std::uint16_t>(ip::header_size + 8);
      h.id = r.id;
      h.protocol = r.protocol;
      h.source = r.source;
      h.destination = r.destination;
      r.buf.clear(0);
      auto b = r.buf.append(std::min<std::uint32_t>(ip::header_size + 8, r.buf.capacity()));
      if (b.size() >= ip::header_size + 8) {
        ip::write(b.first(ip::header_size), h);
        if (auto q = ip::parse(b.first(ip::header_size + 8), false))
          send_icmp_error(ip::icmp::time_exceeded, ip::icmp::reassembly_time_exceeded, *q);
      }
    }
    r.buf.reset();
    r.deadline = time::instant::max();
  }
}

} // namespace vtr::net
