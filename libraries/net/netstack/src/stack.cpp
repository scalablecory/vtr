#include <vtr/net/stack.hpp>
#include <vtr/udp/udp.hpp>

#include <cstring>

namespace vtr::net {

using namespace detail;

namespace {
constexpr std::uint32_t frame_headroom = 0;
constexpr std::size_t max_frame = 1514;

// Domain-separation constants for the subkeys derived from stack_config::secret.
constexpr std::uint64_t purpose_isn = 0x69736e, purpose_port = 0x706f7274, purpose_rng = 0x726e67,
                        purpose_index = 0x696478;
constexpr time::duration defend_interval = time::seconds(10);        // RFC 5227 DEFEND_INTERVAL
constexpr time::duration announce_interval = time::seconds(2);       // RFC 5227 ANNOUNCE_INTERVAL
constexpr time::duration igmp_unsolicited = time::seconds(10);       // RFC 2236 8.10
constexpr time::duration igmpv1_router_timeout = time::seconds(400); // RFC 2236 8.12
const io::ipv4_address all_routers = io::ipv4_address::from_octets(224, 0, 0, 2);
const io::ipv4_address all_systems = io::ipv4_address::from_octets(224, 0, 0, 1);
constexpr std::uint16_t ephemeral_min = 49152, ephemeral_count = 16384; // RFC 6335
} // namespace

stack::stack(const stack_config& cfg, time::clock_ref clock, buffer_pool& tx_pool,
             std::span<std::byte> tcp_memory, const tables& t, const protocol_hooks& hooks) noexcept
    : cfg_(cfg), hooks_(&hooks), isn_key_(random::derive(cfg.secret, purpose_isn)),
      port_key_(random::derive(cfg.secret, purpose_port)),
      index_key_(random::derive(cfg.secret, purpose_index)), clock_(clock), pool_(&tx_pool),
      pending_(t.pending), conns_(t.conns), conn_index_(t.conn_index), timer_heap_(t.timer_heap),
      due_(t.due), listeners_(t.listeners), udps_(t.udps), groups_(t.groups),
      rng_(random::derive(cfg.secret, purpose_rng)), reasm_(t.reasm), tcp_memory_(tcp_memory),
      path_mtus_(t.path_mtus) {
  VTR_ASSERT(cfg.ttl != 0); // RFC 1122 3.2.1.7: MUST NOT send a datagram with TTL 0
  VTR_ASSERT(std::has_single_bit(conn_index_.size()) || conn_index_.empty());
  VTR_ASSERT(conn_index_.size() >= 2 * conns_.size() && timer_heap_.size() == conns_.size() &&
             due_.size() == conns_.size());
  icmp_tokens_ = std::uint64_t{cfg_.icmp_error_burst} * 1000;
  challenge_.jitter = [](void* ctx, std::uint32_t bound) noexcept {
    return static_cast<stack*>(ctx)->rng_.below(bound);
  };
  challenge_.jitter_ctx = this;
  challenge_.per_window = cfg_.challenge_acks_per_window;
  arp_ = ethernet::neighbor_cache<16>(cfg_.neighbors);
  challenge_.window = cfg_.challenge_ack_window;
  for (auto& e : conn_index_)
    e = -1;
  VTR_ASSERT(tcp_memory.size() >=
             tcp_memory_needed(conns_.size(), cfg.tcp_rx_buffer, cfg.tcp_tx_buffer));
  if (cfg_.tcp.mss > 1460)
    cfg_.tcp.mss = 1460;
}

stack::~stack() {
  // Sockets must be closed and operations finished first; queued wakeups are dropped.
  while (auto* w = wake_list_.pop_front())
    (void)w;
}

void stack::attach(transmit_fn fn, void* ctx, io::packet_capabilities caps) noexcept {
  transmit_ = fn;
  transmit_ctx_ = ctx;
  caps_ = caps;
  if (caps_.mtu < 576)
    caps_.mtu = 576;
  const auto mss = static_cast<std::uint16_t>(caps_.mtu - 40);
  if (cfg_.tcp.mss > mss)
    cfg_.tcp.mss = mss;
}

// --- wakeups ------------------------------------------------------------------------------------

bool stack::register_waiter(wait_node& w, wait_node*& field, std::coroutine_handle<> h,
                            io::cancel_token t) noexcept {
  if (t.requested()) {
    w.canceled = true;
    return false;
  }
  VTR_ASSERT(field == nullptr); // one operation of each kind at a time
  w.handle = h;
  w.owner = this;
  w.registered = &field;
  field = &w;
  t.register_callback(w, &on_cancel);
  return true;
}

void stack::wake(wait_node*& field) noexcept {
  wait_node* w = field;
  if (!w)
    return;
  field = nullptr;
  w->registered = nullptr;
  w->unregister();
  wake_list_.push_back(*w);
}

void stack::on_cancel(io::cancel_registration* r) noexcept {
  auto* w = static_cast<wait_node*>(r);
  if (w->registered && *w->registered == w) {
    *w->registered = nullptr;
    w->registered = nullptr;
    w->canceled = true;
    w->owner->wake_list_.push_back(*w);
  }
}

void stack::unregister_waiter(wait_node& w) noexcept {
  w.unregister();
  if (w.registered && *w.registered == &w)
    *w.registered = nullptr;
  w.registered = nullptr;
  if (w.in_wake_list())
    intrusive_list<wait_node, wake_hook>::erase(w);
}

bool stack::poll() noexcept {
  bool progress = false;
  const time::instant now = clock_.now();
  if (now >= next_deadline_) {
    service_timers(now);
    progress = true;
  }
  // Resume everything queued so far; wakeups queued while resuming wait for the next poll.
  intrusive_list<wait_node, wake_hook> batch;
  while (auto* w = wake_list_.pop_front())
    batch.push_back(*w);
  while (auto* w = batch.pop_front()) {
    progress = true;
    w->handle.resume();
  }
  return progress;
}

time::instant stack::next_deadline() const noexcept {
  return wake_list_.empty() ? next_deadline_ : time::instant{};
}

void stack::recompute_deadline() noexcept {
  time::instant t = arp_.next_deadline();
  if (heap_size_ > 0)
    t = std::min(t, conns_[timer_heap_[0]].timer_at);
  for (auto& r : reasm_)
    t = std::min(t, r.deadline);
  for (auto& g : groups_)
    t = std::min(t, g.report_at);
  for (const auto& p : path_mtus_)
    if (p.mtu != 0)
      t = std::min(t, p.expires);
  next_deadline_ = std::min({t, announce_at_, tx_retry_at_, rx_retry_at_});
}

void stack::start_device_backoff(wait_node& w, time::duration delay) noexcept {
  VTR_ASSERT(rx_retry_waiter_ == nullptr); // one receive loop per stack
  rx_retry_waiter_ = &w;
  if (delay == time::duration::zero()) { // a device error
    ++stats_.device_errors;
    rx_retry_at_ = clock_.now() + rx_retry_backoff_;
    rx_retry_backoff_ = std::min(rx_retry_backoff_ * 2, detail::rx_retry_max_delay);
  } else {
    rx_retry_at_ = clock_.now() + delay;
  }
  note_deadline(rx_retry_at_);
}

void stack::end_device_backoff(wait_node& w) noexcept {
  if (rx_retry_waiter_ == &w) { // destroyed while waiting
    rx_retry_waiter_ = nullptr;
    rx_retry_at_ = time::instant::max();
  }
  if (w.in_wake_list())
    intrusive_list<wait_node, wake_hook>::erase(w);
}

void stack::service_timers(time::instant now) noexcept {
  if (now >= announce_at_) {
    announce_at_ = time::instant::max();
    if (cfg_.ip.configured())
      send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {},
               cfg_.ip.address);
  }
  arp_.service(
      now,
      [&](io::ipv4_address ip) {
        ++stats_.arp_requests;
        send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {}, ip);
      },
      [&](io::ipv4_address ip) { flush_pending(ip, std::nullopt); });
  if (hooks_->tcp_timers)
    hooks_->tcp_timers(*this, now);
  if (now >= tx_retry_at_ && hooks_->tcp_retry_output) // only TCP output is ever blocked
    hooks_->tcp_retry_output(*this);
  if (now >= rx_retry_at_) {
    rx_retry_at_ = time::instant::max();
    if (auto* w = std::exchange(rx_retry_waiter_, nullptr))
      wake_list_.push_back(*w);
  }
  expire_path_mtus(now);
  if (hooks_->reasm_expire)
    hooks_->reasm_expire(*this, now);
  if (hooks_->igmp_service)
    hooks_->igmp_service(*this, now);
  recompute_deadline();
}

// --- protocol hooks (stack_limits: only the protocols a composition has slots for) ---------

void stack::hook_tcp_timers(stack& s, time::instant now) noexcept { s.service_connections(now); }
void stack::hook_tcp_retry_output(stack& s) noexcept { s.retry_blocked_output(); }
void stack::hook_tcp_input(stack& s, const ip::parsed& pk) noexcept { s.on_tcp(pk); }
void stack::hook_reasm_input(stack& s, const ip::parsed& pk) noexcept { s.on_fragment(pk); }
void stack::hook_reasm_expire(stack& s, time::instant now) noexcept { s.expire_reassembly(now); }
void stack::hook_igmp_input(stack& s, const ip::parsed& pk) noexcept { s.on_igmp(pk); }
void stack::hook_igmp_service(stack& s, time::instant now) noexcept { s.service_groups(now); }

void stack::hook_tcp_abort_all(stack& s) noexcept {
  for (auto& c : s.conns_) {
    if (!c.in_use || c.c.finished())
      continue;
    c.c.abort();
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::service_connections(time::instant now) noexcept {
  // Take the due connections off the heap first, so each runs its timer once per pass.
  std::size_t n = 0;
  while (heap_size_ > 0 && conns_[timer_heap_[0]].timer_at <= now) {
    due_[n++] = timer_heap_[0];
    set_timer(conns_[timer_heap_[0]], time::instant::max()); // removes it
  }
  for (std::size_t i = 0; i < n; ++i) {
    auto& c = conns_[due_[i]];
    if (!c.in_use)
      continue;
    const unsigned before = c.c.timeouts_in_a_row();
    c.c.on_timer(now);
    // R1 (RFC 9293 MUST-20, RFC 1122 4.2.3.5: at least 3 retransmissions): advise IP that
    // the path may be broken, so the next hop is resolved again.
    if (before < tcp_r1 && c.c.timeouts_in_a_row() >= tcp_r1)
      arp_.suspect(cfg_.ip.next_hop(c.remote.address()), now);
    if (c.c.take_mss_reduction()) { // a black hole: every connection to it shares the estimate
      ++stats_.path_mtu_black_holes;
      lower_path_mtu(c.remote.address(), 576, now); // runs after_change on each connection
      if (!c.in_use)
        continue;
    }
    flush_conn(c);
    after_change(c);
  }
}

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

bool stack::send_frame(vtr::lease f) noexcept {
  if (!transmit_) {
    ++stats_.tx_dropped;
    return true; // no device: nothing to wait for
  }
  ++stats_.tx_frames;
  if (!transmit_(transmit_ctx_, std::move(f))) {
    ++stats_.tx_dropped;
    return false;
  }
  return true;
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
                        io::ipv4_address dst, std::uint8_t ttl) noexcept {
  ip::header h;
  h.total_length = static_cast<std::uint16_t>(ip::header_size + f.size());
  h.id = ip_id_++;
  h.dont_fragment = true;
  h.ttl = ttl;
  if (proto == ip::proto::tcp || proto == ip::proto::udp)
    h.tos = cfg_.tos;
  h.protocol = proto;
  h.source = src;
  h.destination = dst;
  ip::write(f.prepend(ip::header_size), h);
}

bool stack::send_ipv4(vtr::lease f, io::ipv4_address dst) noexcept {
  auto eth = f.prepend(ethernet::header_size);
  ethernet::header h{{}, cfg_.mac, ethernet::type_ipv4};
  const time::instant now = clock_.now();
  if (dst.is_broadcast() || (cfg_.ip.configured() && dst == cfg_.ip.subnet_broadcast())) {
    h.destination = io::mac_address::broadcast();
  } else if (dst.is_multicast()) {
    h.destination = io::mac_address::for_ipv4_multicast(dst);
  } else {
    const io::ipv4_address hop = cfg_.ip.next_hop(dst);
    if (hop.is_any()) {
      ++stats_.tx_dropped;
      return true;
    }
    if (auto mac = arp_.lookup(hop, now)) {
      h.destination = *mac;
      note_deadline(arp_.next_deadline()); // a stale entry resolves again
    } else {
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
      if (arp_.want_request(hop, now)) {
        ++stats_.arp_requests;
        send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), cfg_.ip.address, {}, hop);
      }
      drop_orphaned_pending(); // want_request may have evicted another resolution
      note_deadline(arp_.next_deadline());
      return true;
    }
  }
  ethernet::write(eth, h);
  return send_frame(std::move(f));
}

void stack::drop_orphaned_pending() noexcept {
  for (auto& p : pending_)
    if (!p.frame.empty() && !arp_.known(p.next_hop)) {
      ++stats_.arp_pending_dropped;
      p.frame.reset();
    }
}

void stack::flush_pending(io::ipv4_address ip, std::optional<io::mac_address> mac) noexcept {
  for (auto& p : pending_) {
    if (p.frame.empty() || p.next_hop != ip)
      continue;
    if (!mac) {
      ++stats_.arp_pending_dropped;
      p.frame.reset();
      continue;
    }
    ethernet::store_mac(p.frame.bytes().data(), *mac);
    send_frame(std::move(p.frame));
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

void stack::configure(const ip::interface_config& c) noexcept {
  const bool changed = c.address != cfg_.ip.address;
  cfg_.ip = c;
  arp_.clear();
  address_lost_ = false;
  defended_once_ = false;
  announce_at_ = time::instant::max();
  if (c.configured()) { // ARP announcements, ANNOUNCE_NUM (2) of them (RFC 5227 2.3)
    send_arp(ethernet::arp_op::request, io::mac_address::broadcast(), c.address, {}, c.address);
    announce_at_ = clock_.now() + announce_interval;
    // Report memberships again from the new address.
    if (changed)
      for (auto& g : groups_)
        if (!g.group.is_any())
          g.report_at = clock_.now();
  }
  recompute_deadline();
}

// --- IGMPv2 (RFC 2236) --------------------------------------------------------------------------

void stack::send_igmp(std::uint8_t type, io::ipv4_address group, io::ipv4_address dst) noexcept {
  // TTL 1 and the Router Alert option (RFC 2236 section 2).
  constexpr std::uint32_t hl = ip::header_size + ip::router_alert_size;
  vtr::lease f = new_frame();
  if (f.empty())
    return;
  f.clear(static_cast<std::uint32_t>(ethernet::header_size + hl));
  ip::igmp::write(f.append(ip::igmp::size), type, group);
  ip::header h;
  h.header_length = hl;
  h.total_length = static_cast<std::uint16_t>(hl + ip::igmp::size);
  h.id = ip_id_++;
  h.ttl = 1;
  h.protocol = ip::proto::igmp;
  h.source = cfg_.ip.address;
  h.destination = dst;
  auto hdr = f.prepend(hl);
  ip::write_router_alert(hdr.subspan(ip::header_size));
  ip::write(hdr, h);
  send_ipv4(std::move(f), dst);
}

bool stack::join_group(io::ipv4_address g) noexcept {
  if (!g.is_multicast())
    return false;
  for (auto& x : groups_)
    if (x.group == g)
      return true;
  for (auto& x : groups_) {
    if (!x.group.is_any())
      continue;
    x.group = g;
    // Unsolicited report now, repeated once after a random delay up to the Unsolicited
    // Report Interval (RFC 2236 3), in case the first is lost. 224.0.0.1 is never reported.
    if (g != all_systems) {
      ++stats_.igmp_reports;
      send_igmp(igmpv1_querier_until_ > clock_.now() ? ip::igmp::v1_report : ip::igmp::v2_report, g,
                g);
      x.last_reporter = true;
      x.report_at = clock_.now() + time::microseconds(rng_.between(1, igmp_unsolicited.count_us()));
      recompute_deadline();
    }
    return true;
  }
  return false;
}

void stack::leave_group(io::ipv4_address g) noexcept {
  for (auto& x : groups_) {
    if (x.group != g || g.is_any())
      continue;
    // RFC 2236 3: send a Leave if we were the last host to report, and no v1 querier is
    // present (v1 has no Leave).
    if (x.last_reporter && igmpv1_querier_until_ <= clock_.now() && g != all_systems) {
      ++stats_.igmp_leaves;
      send_igmp(ip::igmp::leave, g, all_routers);
    }
    x = group_slot{};
  }
  recompute_deadline();
}

void stack::service_groups(time::instant now) noexcept {
  for (auto& x : groups_) {
    if (x.group.is_any() || now < x.report_at)
      continue;
    x.report_at = time::instant::max();
    ++stats_.igmp_reports;
    send_igmp(igmpv1_querier_until_ > now ? ip::igmp::v1_report : ip::igmp::v2_report, x.group,
              x.group);
    x.last_reporter = true;
  }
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
    if (dst == io::ipv4_address::from_octets(224, 0, 0, 1))
      return true;
    for (auto& g : groups_)
      if (g.group == dst)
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
  else if (p == ip::proto::igmp && hooks_->igmp_input)
    hooks_->igmp_input(*this, pk);
  else {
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
  reasm_slot* slot = nullptr;
  for (auto& r : reasm_)
    if (!r.buf.empty() && r.source == pk.h.source && r.destination == pk.h.destination &&
        r.id == pk.h.id && r.protocol == pk.h.protocol) {
      slot = &r;
      break;
    }
  if (!slot) {
    for (auto& r : reasm_)
      if (r.buf.empty()) {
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
    if (res == R::overlap)
      ++stats_.reassembly_overlaps;
    ++stats_.fragments_dropped;
    slot->buf.reset();
    slot->deadline = time::instant::max();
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
    if (r.buf.empty() || now < r.deadline)
      continue;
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

// --- ICMP ---------------------------------------------------------------------------------------

bool stack::icmp_token(time::instant now) noexcept {
  const std::uint64_t cap = std::uint64_t{cfg_.icmp_error_burst} * 1000;
  if (now > icmp_refill_) {
    const auto ms = static_cast<std::uint64_t>((now - icmp_refill_).count_ms());
    if (ms > 0) {
      icmp_tokens_ = std::min(cap, icmp_tokens_ + ms * cfg_.icmp_errors_per_second);
      icmp_refill_ = icmp_refill_ + time::milliseconds(static_cast<std::int64_t>(ms));
    }
  }
  if (icmp_tokens_ < 1000)
    return false;
  icmp_tokens_ -= 1000;
  return true;
}

void stack::send_icmp_error(std::uint8_t type, std::uint8_t code, const ip::parsed& pk) noexcept {
  // RFC 1122 3.2.2: never about an ICMP error, a datagram to a broadcast or multicast
  // address, a non-initial fragment, or from a source that is not a unique host.
  if (!cfg_.ip.configured() || pk.h.destination != cfg_.ip.address || pk.h.fragment_offset != 0 ||
      pk.h.source.is_any() || pk.h.source.is_broadcast() || pk.h.source.is_multicast() ||
      pk.h.source == cfg_.ip.subnet_broadcast() || (pk.h.source.value >> 24) == 127)
    return;
  if (pk.h.protocol == ip::proto::icmp &&
      (pk.payload.empty() || ip::icmp::is_error(std::to_integer<std::uint8_t>(pk.payload[0]))))
    return;
  if (!icmp_token(clock_.now())) {
    ++stats_.icmp_errors_rate_limited;
    return;
  }
  const std::byte* start = pk.payload.data() - pk.h.header_length;
  const std::size_t orig =
      std::min<std::size_t>(pk.h.header_length + pk.payload.size(), ip::icmp::max_error_size);
  vtr::lease f = begin_ipv4(ip::icmp::header_size + orig);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(ip::icmp::header_size + orig));
  std::memset(out.data(), 0, ip::icmp::header_size);
  out[0] = std::byte{type};
  out[1] = std::byte{code};
  std::memcpy(out.data() + ip::icmp::header_size, start, orig);
  store_be16(out.data() + 2, ip::checksum(out));
  ++stats_.icmp_errors_sent;
  finish_ipv4(f, ip::proto::icmp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

std::uint16_t stack::path_mtu(io::ipv4_address dst) const noexcept {
  for (const auto& p : path_mtus_)
    if (p.mtu != 0 && p.dst == dst)
      return std::min(p.mtu, caps_.mtu);
  return caps_.mtu;
}

void stack::lower_path_mtu(io::ipv4_address dst, std::uint16_t mtu, time::instant now) noexcept {
  // RFC 1191 allows 68; anything under 576 is clamped (RFC 8900 2.3: a forged small MTU
  // would otherwise force tiny segments; every IPv4 host takes 576, RFC 1122 3.3.3).
  constexpr std::uint16_t floor = 576;
  if (mtu < floor) {
    ++stats_.path_mtu_clamped;
    mtu = floor;
  }
  if (mtu >= path_mtu(dst) || path_mtus_.empty())
    return; // only ever lowered by an error (RFC 1191 6.1); it grows back by ageing
  ++stats_.path_mtu_lowered;
  path_mtu_entry* slot = nullptr;
  for (auto& p : path_mtus_)
    if (p.mtu != 0 && p.dst == dst)
      slot = &p;
  for (auto& p : path_mtus_)
    if (!slot && p.mtu == 0)
      slot = &p;
  io::ipv4_address evicted{};
  if (!slot) { // full: the estimate that would expire first goes
    slot = &path_mtus_[0];
    for (auto& p : path_mtus_)
      if (p.expires < slot->expires)
        slot = &p;
    evicted = slot->dst;
  }
  *slot = {dst, mtu, now + detail::path_mtu_age};
  if (!evicted.is_any())
    apply_path_mtu(evicted); // back to the interface MTU; an error lowers it again
  apply_path_mtu(dst);
  recompute_deadline();
}

void stack::apply_path_mtu(io::ipv4_address dst) noexcept {
  if (hooks_->tcp_path_mtu) // UDP reads the estimate when it sends
    hooks_->tcp_path_mtu(*this, dst);
}

void stack::hook_tcp_path_mtu(stack& s, io::ipv4_address dst) noexcept {
  const std::uint16_t mtu = s.path_mtu(dst);
  for (auto& c : s.conns_) {
    if (!c.in_use || c.remote.address() != dst)
      continue;
    c.c.set_path_mtu(mtu);
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::expire_path_mtus(time::instant now) noexcept {
  for (auto& p : path_mtus_) {
    if (p.mtu == 0 || p.expires > now)
      continue;
    const io::ipv4_address dst = p.dst;
    p = {};
    ++stats_.path_mtu_expired;
    apply_path_mtu(dst);
  }
}

void stack::on_icmp_error(const ip::icmp::error_info& e) noexcept {
  ++stats_.icmp_errors_received;
  if (e.original_source != cfg_.ip.address || e.type == ip::icmp::source_quench ||
      e.type == ip::icmp::redirect) { // RFC 6633: ignore source quench; no routing table
    ++stats_.icmp_errors_ignored;
    return;
  }
  const std::uint16_t sport = load_be16(e.transport.data());
  const std::uint16_t dport = load_be16(e.transport.data() + 2);
  bool hard = false;
  io::error err = io::error::host_unreachable;
  if (e.type == ip::icmp::dest_unreachable) {
    switch (e.code) {
    case ip::icmp::net_unreachable:
      err = io::error::network_unreachable;
      break;
    case ip::icmp::protocol_unreachable:
    case ip::icmp::port_unreachable:
      err = io::error::connection_refused;
      hard = true;
      break;
    case ip::icmp::fragmentation_needed:
      err = io::error::message_too_long;
      break;
    default:
      break;
    }
  }
  // Path MTU discovery (RFC 1191): the next-hop MTU, or the plateau below the quoted
  // datagram's length when the router did not give one (or gave one the datagram fits).
  const bool frag_needed =
      e.type == ip::icmp::dest_unreachable && e.code == ip::icmp::fragmentation_needed;
  const std::uint16_t reported = e.next_hop_mtu != 0 && e.next_hop_mtu < e.quoted_length
                                     ? e.next_hop_mtu
                                     : ip::icmp::plateau_below(e.quoted_length);
  if (e.protocol == ip::proto::tcp) {
    if (hooks_->tcp_icmp_error &&
        hooks_->tcp_icmp_error(*this, e, err, hard, frag_needed, reported))
      return;
  } else if (e.protocol == ip::proto::udp) {
    for (auto& u : udps_) {
      if (!u.in_use || u.port != sport)
        continue;
      if (frag_needed)
        lower_path_mtu(e.original_destination, reported, clock_.now());
      u.error = {e.type,
                 e.code,
                 {e.original_destination, dport},
                 e.reporter,
                 frag_needed ? path_mtu(e.original_destination) : std::uint16_t{0}};
      u.has_error = true;
      return;
    }
  }
  ++stats_.icmp_errors_ignored;
}

bool stack::hook_tcp_icmp_error(stack& s, const ip::icmp::error_info& e, io::error err, bool hard,
                                bool frag_needed, std::uint16_t reported) noexcept {
  const std::uint16_t sport = load_be16(e.transport.data());
  const std::uint16_t dport = load_be16(e.transport.data() + 2);
  const io::ipv4_endpoint local{e.original_source, sport}, remote{e.original_destination, dport};
  conn_slot* c = s.find_conn(local, remote, true);
  if (!c)
    return false;
  const tcp::seq quoted{load_be32(e.transport.data() + 4)};
  if (frag_needed) {
    if (!c->c.in_flight(quoted)) {
      ++s.stats_.icmp_errors_ignored; // RFC 5927 4.1: forged, or about a stale segment
      return true;
    }
    s.lower_path_mtu(remote.address(), reported, s.clock_.now()); // flushes the connections
    return true;
  }
  if (!c->c.on_icmp_error(err, hard, quoted)) {
    ++s.stats_.icmp_errors_ignored; // RFC 5927: not in the send window
    return true;
  }
  s.flush_conn(*c);
  s.after_change(*c);
  return true;
}

void stack::on_icmp(const ip::parsed& pk) noexcept {
  const auto& d = pk.payload;
  // Echo requests to broadcast or multicast addresses are silently discarded (RFC 1122
  // 3.2.2.6 permits it; it avoids amplification). Errors arrive at our unicast address.
  if (d.size() < ip::icmp::header_size || pk.h.destination != cfg_.ip.address ||
      !cfg_.ip.configured() || ip::checksum(d) != 0)
    return;
  const auto type = std::to_integer<std::uint8_t>(d[0]);
  if (ip::icmp::is_error(type)) {
    if (auto e = ip::icmp::parse_error(d, pk.h.source))
      on_icmp_error(*e);
    else
      ++stats_.icmp_errors_ignored;
    return;
  }
  if (type != ip::icmp::echo_request)
    return; // other informational messages: silently discarded (RFC 1122 3.2.2)
  ++stats_.icmp_echo;
  // A request reassembled from fragments may not fit one frame. Fragmentation on send is
  // not implemented, so the reply is truncated to the largest one (RFC 1122 3.2.2.6, MUST).
  const std::size_t n = std::min(d.size(), max_frame - ethernet::header_size - ip::header_size);
  vtr::lease f = begin_ipv4(n);
  if (f.empty())
    return;
  auto out = f.append(static_cast<std::uint32_t>(n));
  std::memcpy(out.data(), d.data(), n);
  out[0] = std::byte{ip::icmp::echo_reply};
  store_be16(out.data() + 2, 0);
  store_be16(out.data() + 2, ip::checksum(out));
  finish_ipv4(f, ip::proto::icmp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

void stack::on_igmp(const ip::parsed& pk) noexcept {
  const auto& d = pk.payload;
  // The checksum covers the whole IGMP message (RFC 2236 2.3).
  if (d.size() < ip::igmp::size || ip::checksum(d) != 0)
    return;
  const auto type = std::to_integer<std::uint8_t>(d[0]);
  const io::ipv4_address group{load_be32(d.data() + 4)};
  const time::instant now = clock_.now();
  if (type == ip::igmp::v1_report || type == ip::igmp::v2_report) {
    // Another member reported: cancel our pending report (RFC 2236 3, suppression).
    for (auto& g : groups_)
      if (!g.group.is_any() && g.group == group && pk.h.source != cfg_.ip.address) {
        g.report_at = time::instant::max();
        g.last_reporter = false;
      }
    return;
  }
  if (type != ip::igmp::membership_query)
    return;
  // Max Response Time in tenths of a second; 0 means an IGMPv1 query (RFC 2236 4).
  std::int64_t max_resp_us = std::int64_t{std::to_integer<std::uint8_t>(d[1])} * 100'000;
  if (max_resp_us == 0) {
    igmpv1_querier_until_ = now + igmpv1_router_timeout;
    max_resp_us = 10'000'000;
  }
  for (auto& g : groups_) {
    if (g.group.is_any() || g.group == all_systems || (!group.is_any() && group != g.group))
      continue;
    // Report after a random delay in (0, Max Response Time], keeping an earlier pending one.
    const time::instant at = now + time::microseconds(rng_.between(1, max_resp_us));
    if (at < g.report_at)
      g.report_at = at;
  }
  recompute_deadline();
}

void stack::on_udp(vtr::lease& frame, const ip::parsed& pk) noexcept {
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  auto u = udp::parse(pk.payload, pk.h.source, pk.h.destination, verify);
  if (!u) {
    ++stats_.bad_udp;
    return;
  }
  for (auto& s : udps_) {
    if (!s.in_use || s.port != u->h.destination_port)
      continue;
    if (s.count == udp_queue) {
      ++stats_.udp_queue_drops;
      return;
    }
    auto& q = s.queue[(s.head + s.count) % udp_queue];
    // Keep the received frame; trim its active region to the UDP payload.
    const auto start = static_cast<std::uint32_t>(u->payload.data() - frame.bytes().data());
    const auto len = static_cast<std::uint32_t>(u->payload.size());
    q.frame = std::move(frame);
    q.frame.trim_front(start);
    q.frame.trim_back(q.frame.size() - len);
    q.source = {pk.h.source, u->h.source_port};
    q.destination = pk.h.destination;
    ++s.count;
    wake(s.reader);
    return;
  }
  // No socket: port unreachable for unicast datagrams (RFC 1122 4.1.3.1); send_icmp_error
  // skips broadcast and multicast destinations.
  ++stats_.udp_no_port;
  send_icmp_error(ip::icmp::dest_unreachable, ip::icmp::port_unreachable, pk);
}

void stack::send_reset(const ip::parsed& pk, const tcp::segment& s) noexcept {
  if (s.has(tcp::flag::rst) || pk.h.destination != cfg_.ip.address)
    return;
  tcp::segment r;
  r.source_port = s.destination_port;
  r.destination_port = s.source_port;
  if (s.has(tcp::flag::ack)) {
    r.sequence = s.acknowledgment;
    r.flags = tcp::flag::rst;
  } else {
    r.acknowledgment = s.sequence + s.length();
    r.flags = tcp::flag::rst | tcp::flag::ack;
  }
  vtr::lease f = begin_ipv4(tcp::header_size);
  if (f.empty())
    return;
  ++stats_.tcp_resets_sent;
  tcp::write(f.append(tcp::header_size), r, cfg_.ip.address, pk.h.source,
             caps_.tx_checksum_offload);
  finish_ipv4(f, ip::proto::tcp, cfg_.ip.address, pk.h.source, cfg_.ttl);
  send_ipv4(std::move(f), pk.h.source);
}

void stack::on_tcp(const ip::parsed& pk) noexcept {
  if (pk.h.destination != cfg_.ip.address || !cfg_.ip.configured())
    return;
  const bool verify = cfg_.verify_checksums && !caps_.rx_checksum_validated && !rx_l4_ok_;
  auto s = tcp::parse(pk.payload, pk.h.source, pk.h.destination, verify);
  if (!s) {
    ++stats_.bad_tcp;
    return;
  }
  const io::ipv4_endpoint local{pk.h.destination, s->destination_port},
      remote{pk.h.source, s->source_port};
  const time::instant now = clock_.now();
  if (conn_slot* c = find_conn(local, remote)) {
    c->c.on_segment(*s, now);
    flush_conn(*c);
    after_change(*c);
    return;
  }
  // New connection?
  if (s->has(tcp::flag::syn) && !s->has(tcp::flag::ack) && !s->has(tcp::flag::rst)) {
    for (std::size_t li = 0; li < listeners_.size(); ++li) {
      auto& l = listeners_[li];
      if (!l.in_use || l.port != local.port())
        continue;
      // Accepted connections waiting in the backlog cap the listener. A half-open
      // connection may take any free slot; when none is left, alloc_conn reclaims a closed
      // one or evicts the oldest half-open one (decision 0022, RFC 4987 3.3 "oldest
      // drop"), or the SYN is dropped while connections are draining.
      if (l.count >= accept_backlog) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      auto idx = alloc_conn(true, remote.address());
      if (!idx) {
        ++stats_.tcp_syn_dropped;
        return;
      }
      auto& c = conns_[*idx];
      c.local = local;
      c.remote = remote;
      index_insert(c);
      c.listener = static_cast<std::int16_t>(li);
      c.c.set_path_mtu(path_mtu(remote.address()));
      c.c.open_passive(*s, make_isn(local, remote), now);
      flush_conn(c);
      after_change(c);
      return;
    }
  }
  send_reset(pk, *s);
}

// --- TCP connections
// ---------------------------------------------------------------------------------

std::optional<std::uint16_t> stack::alloc_conn(bool for_syn, io::ipv4_address peer) noexcept {
  for (std::size_t i = 0; i < conns_.size(); ++i) {
    auto& c = conns_[i];
    if (c.in_use)
      continue;
    c.in_use = true;
    c.attached = false;
    c.queued = false;
    c.connecting = false;
    c.output_blocked = false;
    c.ttl = 0;
    c.listener = -1;
    ++c.generation;
    const std::size_t per = std::size_t{cfg_.tcp_rx_buffer} + cfg_.tcp_tx_buffer;
    auto mem = tcp_memory_.subspan(i * per, per);
    // No window scaling with an off-link peer until timestamps and PAWS exist (phase 9):
    // at hundreds of MB/s a scaled window lets the sequence space wrap within a segment's
    // possible lifetime, and an old duplicate could be accepted. On the local link the
    // wrap time is far above any delay a frame can see. 64 KiB is the window off-link.
    tcp::config tc = cfg_.tcp;
    tc.window_scaling = tc.window_scaling && cfg_.ip.on_link(peer);
    c.c.reset(mem.first(cfg_.tcp_rx_buffer), mem.subspan(cfg_.tcp_rx_buffer), tc, &challenge_);
    c.opened = clock_.now();
    return static_cast<std::uint16_t>(i);
  }
  // Every slot is taken. First reclaim a closed-by-the-application connection that has
  // nothing left to deliver: TIME-WAIT, then one whose data the peer has all acknowledged
  // and that waits only on FINs (FIN-WAIT-2, or LAST-ACK and CLOSING after the peer's FIN).
  // Clients that close and reconnect at once (an HTTP server closing keep-alive connections
  // after N requests) find their old connections in these states.
  auto reclaimable = [](const conn_slot& c, bool time_wait_only) noexcept {
    if (!c.in_use || c.attached)
      return false;
    switch (c.c.current()) {
    case tcp::state::time_wait:
      return true;
    case tcp::state::fin_wait_2:
    case tcp::state::last_ack:
    case tcp::state::closing:
      return !time_wait_only && c.c.unsent_or_unacked() == 0;
    default:
      return false;
    }
  };
  for (const bool time_wait_only : {true, false})
    for (auto& c : conns_)
      if (reclaimable(c, time_wait_only)) {
        release_conn(c);
        return alloc_conn(for_syn, peer);
      }
  // A SYN is dropped (its client retransmits it, as when a backlog is full) while
  // connections are draining: they free their slots within a round trip or a scheduling
  // pass (an application that has yet to see EOF and close), and evicting a handshake
  // instead would reset a client that did nothing wrong. A wave of clients that close and
  // reconnect together meets this; a SYN flood does not, and meets eviction. A connection
  // whose peer has closed its window with our data or FIN outstanding is not draining: it
  // waits on the persist timer for as long as the peer allows (until it stops answering,
  // then about six minutes), and must not switch eviction off meanwhile.
  if (for_syn)
    for (auto& c : conns_)
      if (c.in_use) {
        const auto st = c.c.current();
        const bool held_open = c.c.send_window() == 0 && c.c.unsent_or_unacked() > 0;
        if (!held_open && (st == tcp::state::fin_wait_1 || st == tcp::state::fin_wait_2 ||
                           st == tcp::state::closing || st == tcp::state::last_ack ||
                           st == tcp::state::time_wait))
          return std::nullopt;
      }
  // Else evict the oldest half-open (SYN-RECEIVED, not yet accepted) connection, silently:
  // its peer gets a reset if it ever completes. Under a SYN flood the flood's own entries
  // are the oldest, so a legitimate client (or an outgoing connect) still gets a slot, and
  // has as many new SYNs' time to complete its handshake as there are slots.
  conn_slot* oldest = nullptr;
  for (auto& c : conns_)
    if (c.in_use && !c.attached && !c.queued && c.c.current() == tcp::state::syn_received &&
        (!oldest || c.opened < oldest->opened))
      oldest = &c;
  if (!oldest)
    return std::nullopt;
  ++stats_.tcp_syn_evicted;
  release_conn(*oldest);
  return alloc_conn(for_syn, peer);
}

stack::conn_slot* stack::conn(handle_id id) noexcept {
  if (!id.valid() || id.index >= conns_.size())
    return nullptr;
  auto& c = conns_[id.index];
  return c.in_use && c.generation == id.generation ? &c : nullptr;
}

tcp::seq stack::make_isn(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept {
  // RFC 6528: ISN = M + F(localip, localport, remoteip, remoteport, secretkey), with M a
  // 4-microsecond timer and F SipHash-2-4 under a key from the platform entropy source.
  const std::uint64_t w[2] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port()};
  const std::uint64_t h = random::siphash24_words(isn_key_, w);
  return {static_cast<std::uint32_t>(h) + static_cast<std::uint32_t>(clock_.now().ns / 4000)};
}

std::uint16_t stack::ephemeral_port(io::ipv4_endpoint to) noexcept {
  // RFC 6056 3.3.3 (algorithm 3): offset = F(local address, remote address, remote port,
  // secret); try min + (offset + counter) % count, counter advancing on every attempt.
  const std::uint64_t w[2] = {std::uint64_t{cfg_.ip.address.value} << 32 | to.address().value,
                              to.port()};
  const auto offset = static_cast<std::uint32_t>(random::siphash24_words(port_key_, w));
  for (unsigned tries = 0; tries < ephemeral_count; ++tries) {
    const auto p =
        static_cast<std::uint16_t>(ephemeral_min + (offset + port_counter_++) % ephemeral_count);
    bool used = false;
    for (auto& c : conns_)
      used |= c.in_use && c.local.port() == p;
    for (auto& u : udps_)
      used |= u.in_use && u.port == p;
    for (auto& l : listeners_) // a listening port is a service's (RFC 6056 2.2)
      used |= l.in_use && l.port == p;
    if (!used)
      return p;
  }
  return 0;
}

// The frame is taken before the segment: a segment taken from the connection without a
// frame to carry it would be lost until the retransmission timer, with congestion
// control collapsing for what was only a local shortage. Without a frame, or when the
// device refuses one (the segment goes back to the connection), output stops here and
// for every connection until the retry: local backpressure, not loss.
void stack::flush_conn(conn_slot& c) noexcept {
  const time::instant now = clock_.now();
  for (;;) {
    if (tx_retry_at_ != time::instant::max()) {
      c.output_blocked = true; // anything it has waits for the retry
      break;
    }
    vtr::lease f = new_frame();
    if (f.empty()) {
      block_output(c, now);
      break;
    }
    auto o = c.c.next_output(now);
    if (!o)
      break; // the frame goes back to the pool
    o->seg.source_port = c.local.port();
    o->seg.destination_port = c.remote.port();
    const std::size_t hl = tcp::header_length(o->seg);
    VTR_ASSERT(ethernet::header_size + ip::header_size + hl + o->payload_length <= max_frame);
    f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::header_size));
    auto seg = f.append(static_cast<std::uint32_t>(hl + o->payload_length));
    c.c.copy_payload(*o, seg.subspan(hl));
    tcp::write(seg, o->seg, c.local.address(), c.remote.address(), caps_.tx_checksum_offload);
    finish_ipv4(f, ip::proto::tcp, c.local.address(), c.remote.address(), c.ttl ? c.ttl : cfg_.ttl);
    if (!send_ipv4(std::move(f), c.remote.address())) {
      ++stats_.tcp_segments_refused;
      c.c.not_sent(*o);
      block_output(c, now);
      break;
    }
  }
  schedule(c);
  next_deadline_ = std::min({next_deadline_, c.timer_at, tx_retry_at_});
}

void stack::block_output(conn_slot& c, time::instant now) noexcept {
  ++stats_.tcp_output_blocked;
  c.output_blocked = true;
  if (tx_retry_at_ == time::instant::max())
    tx_retry_at_ = now + tx_retry_backoff_;
  note_deadline(tx_retry_at_);
}

// A retry that is blocked again waits twice as long next time (up to
// tx_retry_max_delay); one that flushes everything resets the delay.
void stack::retry_blocked_output() noexcept {
  tx_retry_at_ = time::instant::max();
  tx_retry_backoff_ = std::min(tx_retry_backoff_ * 2, detail::tx_retry_max_delay);
  for (auto& c : conns_) {
    if (!c.in_use || !c.output_blocked)
      continue;
    c.output_blocked = false;
    flush_conn(c);
    after_change(c);
  }
  if (tx_retry_at_ == time::instant::max())
    tx_retry_backoff_ = detail::tx_retry_delay;
}

void stack::after_change(conn_slot& c) noexcept {
  while (const auto t = c.c.take_released()) // acknowledged (or abandoned) lent leases
    c.lent[*t].reset();
  const auto& k = c.c;
  const bool dead = k.finished();
  if (c.reader && (k.sunk() > 0 || k.readable_bytes() > 0 || k.eof() || k.error() || dead))
    wake(c.reader);
  if (c.writer) {
    if (k.error() || !k.can_write()) {
      wake(c.writer);
    } else if (c.writer_owned ? k.external_room() : k.writable_bytes() > 0) {
      auto* op = c.write_op;
      op->written_ = write_now(c, op->l_, op->owned_, op->opt_, op->gather_);
      op->done_ = true;
      wake(c.writer);
    }
  }
  if (c.connector && (k.established_once() || dead))
    wake(c.connector);
  // Completed passive opens go to the listener's backlog.
  if (c.listener >= 0 && !c.queued && !c.attached && k.established_once() && !dead) {
    auto& l = listeners_[c.listener];
    if (l.in_use && l.count < accept_backlog) {
      l.backlog[(l.head + l.count) % accept_backlog] =
          static_cast<std::uint16_t>(&c - conns_.data());
      ++l.count;
      c.queued = true;
      wake(l.acceptor);
    }
  }
  if (dead && !c.attached && !c.queued && !c.connecting)
    release_conn(c);
}

void stack::refill_backlog(std::size_t li) noexcept {
  auto& l = listeners_[li];
  for (auto& c : conns_) {
    if (l.count >= accept_backlog)
      return;
    if (c.in_use && c.listener == static_cast<std::int16_t>(li) && !c.queued && !c.attached &&
        c.c.established_once() && !c.c.finished()) {
      l.backlog[(l.head + l.count) % accept_backlog] =
          static_cast<std::uint16_t>(&c - conns_.data());
      ++l.count;
      c.queued = true;
    }
  }
}

namespace {
void add_tcp(stack_stats& to, const tcp::connection_stats& s) noexcept {
  to.tcp_segments_in += s.segments_in;
  to.tcp_segments_out += s.segments_out;
  to.tcp_retransmissions += s.retransmissions;
  to.tcp_rto_expiries += s.timeouts;
  to.tcp_fast_retransmits += s.fast_retransmits;
  to.tcp_out_of_order += s.out_of_order;
  to.tcp_ranges_dropped += s.ranges_dropped;
  to.tcp_bad_segments += s.bad_segments;
  to.tcp_keepalive_probes += s.keepalive_probes;
  to.tcp_direct_bytes += s.direct_bytes;
}
} // namespace

const stack_stats& stack::stats() const noexcept {
  stack_stats& s = stats_;
  s.challenge_acks_suppressed = challenge_.suppressed;
  s.tcp_segments_in = closed_tcp_.tcp_segments_in;
  s.tcp_segments_out = closed_tcp_.tcp_segments_out;
  s.tcp_retransmissions = closed_tcp_.tcp_retransmissions;
  s.tcp_rto_expiries = closed_tcp_.tcp_rto_expiries;
  s.tcp_fast_retransmits = closed_tcp_.tcp_fast_retransmits;
  s.tcp_out_of_order = closed_tcp_.tcp_out_of_order;
  s.tcp_ranges_dropped = closed_tcp_.tcp_ranges_dropped;
  s.tcp_bad_segments = closed_tcp_.tcp_bad_segments;
  s.tcp_keepalive_probes = closed_tcp_.tcp_keepalive_probes;
  s.tcp_direct_bytes = closed_tcp_.tcp_direct_bytes;
  if (hooks_->tcp_stats)
    hooks_->tcp_stats(*this, s);
  return s;
}

void stack::hook_tcp_stats(const stack& st, stack_stats& s) noexcept {
  for (const auto& c : st.conns_)
    if (c.in_use)
      add_tcp(s, c.c.stats());
}

void stack::release_conn(conn_slot& c) noexcept {
  for (auto& l : c.lent)
    l.reset();
  add_tcp(closed_tcp_, c.c.stats());
  ++stats_.tcp_closed;
  if (const auto e = c.c.error()) {
    if (*e == io::error::timed_out)
      ++stats_.tcp_timed_out;
    else if (*e == io::error::connection_reset || *e == io::error::connection_refused)
      ++stats_.tcp_reset_by_peer;
    else if (*e == io::error::connection_aborted)
      ++stats_.tcp_aborted;
  }
  index_erase(c);
  set_timer(c, time::instant::max());
  c.in_use = false;
  c.listener = -1;
}

std::size_t stack::index_hash(io::ipv4_endpoint local, io::ipv4_endpoint remote) const noexcept {
  const std::uint64_t w[2] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port()};
  return static_cast<std::size_t>(random::siphash24_words(index_key_, w)) &
         (conn_index_.size() - 1);
}

void stack::index_insert(conn_slot& c) noexcept {
  if (c.indexed)
    return;
  std::size_t i = index_hash(c.local, c.remote);
  while (conn_index_[i] >= 0)
    i = (i + 1) & (conn_index_.size() - 1); // never full: twice as many buckets as slots
  conn_index_[i] = static_cast<std::int16_t>(&c - conns_.data());
  c.indexed = true;
}

void stack::index_erase(conn_slot& c) noexcept {
  if (!c.indexed)
    return;
  c.indexed = false;
  const auto me = static_cast<std::int16_t>(&c - conns_.data());
  std::size_t i = index_hash(c.local, c.remote);
  while (conn_index_[i] != me)
    i = (i + 1) & (conn_index_.size() - 1);
  // Backward-shift deletion: move later entries of the run into the hole when their home
  // bucket allows it, so lookups never need tombstones.
  for (std::size_t j = (i + 1) & (conn_index_.size() - 1);;
       j = (j + 1) & (conn_index_.size() - 1)) {
    if (conn_index_[j] < 0)
      break;
    const auto& o = conns_[conn_index_[j]];
    const std::size_t home = index_hash(o.local, o.remote);
    // Movable if home is not in the cyclic range (i, j].
    const bool in_range = i <= j ? (home > i && home <= j) : (home > i || home <= j);
    if (!in_range) {
      conn_index_[i] = conn_index_[j];
      i = j;
    }
  }
  conn_index_[i] = -1;
}

stack::conn_slot* stack::find_conn(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                                   bool finished_too) noexcept {
  if (conn_index_.empty())
    return nullptr; // a stack without TCP connection slots
  for (std::size_t i = index_hash(local, remote); conn_index_[i] >= 0;
       i = (i + 1) & (conn_index_.size() - 1)) {
    auto& c = conns_[conn_index_[i]];
    if (c.in_use && c.local == local && c.remote == remote && (finished_too || !c.c.finished()))
      return &c;
  }
  return nullptr;
}

void stack::schedule(conn_slot& c) noexcept {
  set_timer(c, c.in_use ? c.c.next_deadline() : time::instant::max());
}

void stack::set_timer(conn_slot& c, time::instant t) noexcept {
  c.timer_at = t;
  note_deadline(t);
  if (c.heap_pos < 0) {
    if (t == time::instant::max())
      return;
    c.heap_pos = static_cast<std::int16_t>(heap_size_);
    timer_heap_[heap_size_++] = static_cast<std::uint16_t>(&c - conns_.data());
    heap_up(static_cast<std::size_t>(c.heap_pos));
    return;
  }
  const auto pos = static_cast<std::size_t>(c.heap_pos);
  if (t == time::instant::max()) { // remove: move the last entry here and restore order
    const std::size_t last = --heap_size_;
    c.heap_pos = -1;
    if (pos != last) {
      timer_heap_[pos] = timer_heap_[last];
      conns_[timer_heap_[pos]].heap_pos = static_cast<std::int16_t>(pos);
      heap_up(pos);
      heap_down(static_cast<std::size_t>(conns_[timer_heap_[pos]].heap_pos));
    }
    return;
  }
  heap_up(pos);
  heap_down(static_cast<std::size_t>(c.heap_pos));
}

void stack::heap_swap(std::size_t a, std::size_t b) noexcept {
  std::swap(timer_heap_[a], timer_heap_[b]);
  conns_[timer_heap_[a]].heap_pos = static_cast<std::int16_t>(a);
  conns_[timer_heap_[b]].heap_pos = static_cast<std::int16_t>(b);
}

void stack::heap_up(std::size_t i) noexcept {
  while (i > 0) {
    const std::size_t parent = (i - 1) / 2;
    if (conns_[timer_heap_[parent]].timer_at <= conns_[timer_heap_[i]].timer_at)
      break;
    heap_swap(i, parent);
    i = parent;
  }
}

void stack::heap_down(std::size_t i) noexcept {
  for (;;) {
    const std::size_t l = 2 * i + 1, r = l + 1;
    std::size_t m = i;
    if (l < heap_size_ && conns_[timer_heap_[l]].timer_at < conns_[timer_heap_[m]].timer_at)
      m = l;
    if (r < heap_size_ && conns_[timer_heap_[r]].timer_at < conns_[timer_heap_[m]].timer_at)
      m = r;
    if (m == i)
      return;
    heap_swap(i, m);
    i = m;
  }
}

void stack::detach_conn(handle_id id) noexcept {
  conn_slot* c = conn(id);
  if (!c)
    return;
  c->attached = false;
  if (c->c.readable_bytes() > 0 && !c->c.finished())
    c->c.abort(); // unread data: RFC 9293 3.10.4 / RFC 2525 2.17
  else {
    c->c.shutdown_write();
    c->c.orphan(clock_.now()); // a peer that never sends its FIN cannot hold the slot
  }
  flush_conn(*c);
  after_change(*c);
}

stack_limits stack::limits() const noexcept {
  return {conns_.size(), listeners_.size(), udps_.size(),  pending_.size(),
          reasm_.size(), path_mtus_.size(), groups_.size()};
}

std::size_t stack::connections_in_use() const noexcept {
  std::size_t n = 0;
  for (auto& c : conns_)
    n += c.in_use ? 1 : 0;
  return n;
}

const tcp::connection* stack::connection_for(const tcp_stream& s) const noexcept {
  return const_cast<stack*>(this)->conn(s.id_) ? &const_cast<stack*>(this)->conn(s.id_)->c
                                               : nullptr;
}

// --- sockets
// -------------------------------------------------------------------------------------------

io::result<udp_socket> stack::udp_bind(std::uint16_t port) noexcept {
  if (port == 0)
    port = ephemeral_port({});
  for (auto& u : udps_)
    if (u.in_use && u.port == port)
      return std::unexpected(io::error::address_in_use);
  for (std::size_t i = 0; i < udps_.size(); ++i) {
    auto& u = udps_[i];
    if (u.in_use)
      continue;
    u.in_use = true;
    u.port = port;
    u.head = u.count = 0;
    u.has_error = false;
    u.ttl = 0;
    ++u.generation;
    return udp_socket(this, {static_cast<std::uint16_t>(i), u.generation});
  }
  return std::unexpected(io::error::no_buffer_space);
}

stack::udp_slot* stack::udp(handle_id id) noexcept {
  if (!id.valid() || id.index >= udps_.size())
    return nullptr;
  auto& u = udps_[id.index];
  return u.in_use && u.generation == id.generation ? &u : nullptr;
}

io::result<tcp_listener> stack::tcp_listen(std::uint16_t port) noexcept {
  for (auto& l : listeners_)
    if (l.in_use && l.port == port)
      return std::unexpected(io::error::address_in_use);
  for (std::size_t i = 0; i < listeners_.size(); ++i) {
    auto& l = listeners_[i];
    if (l.in_use)
      continue;
    l.in_use = true;
    l.port = port;
    l.head = l.count = 0;
    return tcp_listener(this, static_cast<std::uint16_t>(i));
  }
  return std::unexpected(io::error::no_buffer_space);
}

stack::connect_awaiter stack::tcp_connect(io::ipv4_endpoint to, io::cancel_token t) noexcept {
  return {this, to, t};
}

// --- tcp_stream
// ------------------------------------------------------------------------------------------

void tcp_stream::close() noexcept {
  if (s_) {
    s_->detach_conn(id_);
    s_ = nullptr;
  }
}

io::result<void> tcp_stream::shutdown_write() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return std::unexpected(io::error::closed);
  c->c.shutdown_write();
  s_->flush_conn(*c);
  s_->after_change(*c);
  return {};
}

void tcp_stream::set_nodelay(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr) {
    c->c.set_nodelay(on);
    s_->flush_conn(*c); // held data may go now
  }
}
void tcp_stream::set_ttl(std::uint8_t ttl) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->ttl = ttl;
}
void tcp_stream::set_quickack(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->c.set_quickack(on);
}
void tcp_stream::set_keepalive(bool on) noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr) {
    c->c.set_keepalive(on, s_->now());
    s_->schedule(*c);
    s_->recompute_deadline();
  }
}
void tcp_stream::mark_urgent() noexcept {
  if (auto* c = s_ ? s_->conn(id_) : nullptr)
    c->c.mark_urgent();
}
std::optional<std::size_t> tcp_stream::urgent_offset() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->c.urgent_offset() : std::nullopt;
}

io::ipv4_endpoint tcp_stream::peer_endpoint() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->remote : io::ipv4_endpoint{};
}
io::ipv4_endpoint tcp_stream::local_endpoint() const noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  return c ? c->local : io::ipv4_endpoint{};
}

tcp_stream::read_awaiter::~read_awaiter() {
  // Destroyed while suspended or before resuming: withdraw the sink (bytes already in it
  // go with the lease, as with any read abandoned after it took data).
  if (sink_offered_)
    if (auto* c = s_ ? s_->conn(id_) : nullptr)
      c->c.take_sunk();
  stack::unregister_waiter(w_);
}

bool tcp_stream::read_awaiter::await_ready() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return true;
  const auto& k = c->c;
  return k.readable_bytes() > 0 || k.eof() || k.error() || k.finished();
}

bool tcp_stream::read_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  auto* c = s_->conn(id_);
  if (!s_->register_waiter(w_, c->reader, h, t_))
    return false;
  c->c.offer_sink(l_.spare()); // in-order data skips the receive ring
  sink_offered_ = true;
  return true;
}

io::completion<std::size_t> tcp_stream::read_awaiter::await_resume() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return {std::unexpected(io::error::closed), std::move(l_)};
  auto& k = c->c;
  // Bytes delivered straight into the lease come first: the ring was empty then.
  const std::size_t direct = sink_offered_ ? k.take_sunk() : 0;
  sink_offered_ = false;
  l_.commit(static_cast<std::uint32_t>(direct));
  if (direct > 0 || k.readable_bytes() > 0) {
    const std::size_t n = direct + k.read(l_.spare());
    l_.commit(static_cast<std::uint32_t>(n - direct));
    s_->flush_conn(*c); // window update
    return {n, std::move(l_)};
  }
  if (w_.canceled)
    return {std::unexpected(io::error::canceled), std::move(l_)};
  if (k.eof())
    return {std::size_t{0}, std::move(l_)};
  if (auto e = k.error())
    return {std::unexpected(*e), std::move(l_)};
  return {std::unexpected(io::error::closed), std::move(l_)};
}

tcp_stream::write_awaiter::~write_awaiter() { stack::unregister_waiter(w_); }

bool tcp_stream::write_awaiter::await_ready() noexcept {
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return true;
  const auto& k = c->c;
  if (l_.size() == 0) // needs no room (a flush or shutdown alone)
    return true;
  return (owned_ ? k.external_room() : k.writable_bytes() > 0) || k.error() || !k.can_write();
}

bool tcp_stream::write_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  auto* c = s_->conn(id_);
  c->writer_owned = owned_;
  c->write_op = this;
  return s_->register_waiter(w_, c->writer, h, t_);
}

std::size_t stack::write_now(conn_slot& c, vtr::lease& l, bool owned, io::write_option o,
                             bool gather) noexcept {
  auto& k = c.c;
  std::size_t n = 0;
  bool whole = true; // the option applies only once the whole region is taken
  if (gather) {
    const io::gather::table t = io::gather::read(l);
    for (std::uint32_t i = t.first; i < t.count && whole; ++i) {
      const std::size_t m = k.write({t.r[i].data, t.r[i].size});
      n += m;
      whole = m == t.r[i].size;
    }
  } else if (owned && l.size() > 0) {
    n = l.size();
    std::uint16_t token = 0;
    while (!c.lent[token].empty()) // a free entry exists: the buffer has a free range
      ++token;
    c.lent[token] = std::move(l);
    (void)k.write_external(c.lent[token].bytes(), token);
  } else {
    n = k.write(l.bytes());
    whole = n == l.size();
  }
  if (whole && o == io::write_option::flush)
    k.push();
  else if (whole && o == io::write_option::flush_and_shutdown_write)
    k.shutdown_write(); // before the output: the FIN can ride on the last segment
  flush_conn(c);
  return n;
}

io::completion<std::size_t> tcp_stream::write_awaiter::await_resume() noexcept {
  // Written by the stack when room appeared; the connection may have failed since, but
  // the bytes are in its send buffer, as with any write that completed before a failure.
  if (done_)
    return {written_, std::move(l_)};
  auto* c = s_ ? s_->conn(id_) : nullptr;
  if (!c)
    return {std::unexpected(io::error::closed), std::move(l_)};
  auto& k = c->c;
  if (auto e = k.error())
    return {std::unexpected(*e), std::move(l_)};
  if (!k.can_write())
    return {std::unexpected(k.write_shut() ? io::error::invalid_argument : io::error::closed),
            std::move(l_)};
  if (l_.size() == 0 || (owned_ ? k.external_room() : k.writable_bytes() > 0)) {
    const std::size_t n = s_->write_now(*c, l_, owned_, opt_, gather_);
    if (opt_ == io::write_option::flush_and_shutdown_write)
      s_->after_change(*c); // as shutdown_write() does
    if (owned_)
      l_.reset(); // sent whole (or empty): an owned write returns no lease
    return {n, std::move(l_)};
  }
  // Without room, the waiter was only ever woken by cancellation: the stack writes for a
  // waiter when room appears.
  return {std::unexpected(io::error::canceled), std::move(l_)};
}

// --- tcp_listener
// -----------------------------------------------------------------------------------------

io::ipv4_endpoint tcp_listener::local_endpoint() const noexcept {
  return s_ ? io::ipv4_endpoint{s_->cfg_.ip.address, s_->listeners_[index_].port}
            : io::ipv4_endpoint{};
}

void tcp_listener::close() noexcept {
  if (!s_)
    return;
  auto& l = s_->listeners_[index_];
  s_->wake(l.acceptor);
  // Connections not yet accepted are reset.
  while (l.count) {
    auto& c = s_->conns_[l.backlog[l.head]];
    l.head = static_cast<std::uint8_t>((l.head + 1) % accept_backlog);
    --l.count;
    c.queued = false;
    c.c.abort();
    s_->flush_conn(c);
    s_->after_change(c);
  }
  // So are half-open ones: completing later, they would belong to no one and never be
  // reclaimed.
  for (auto& c : s_->conns_) {
    if (c.in_use && c.listener == static_cast<std::int16_t>(index_)) {
      c.listener = -1;
      c.c.abort();
      s_->flush_conn(c);
      s_->after_change(c);
    }
  }
  l.in_use = false;
  s_ = nullptr;
}

tcp_listener::accept_awaiter::~accept_awaiter() { stack::unregister_waiter(w_); }

bool tcp_listener::accept_awaiter::await_ready() noexcept {
  return !s_ || !s_->listeners_[index_].in_use || s_->listeners_[index_].count > 0;
}

bool tcp_listener::accept_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->listeners_[index_].acceptor, h, t_);
}

io::result<tcp_stream> tcp_listener::accept_awaiter::await_resume() noexcept {
  if (!s_ || !s_->listeners_[index_].in_use)
    return std::unexpected(io::error::closed);
  auto& l = s_->listeners_[index_];
  while (l.count) {
    const auto i = l.backlog[l.head];
    l.head = static_cast<std::uint8_t>((l.head + 1) % accept_backlog);
    --l.count;
    auto& c = s_->conns_[i];
    c.queued = false;
    if (c.c.finished()) { // reset while waiting in the backlog
      s_->after_change(c);
      continue;
    }
    c.attached = true;
    c.listener = -1; // owned by the application from now on
    // Room in the backlog: connections that completed while it was full take it, so a
    // client waiting for the server to speak first is not left unaccepted.
    s_->refill_backlog(index_);
    return tcp_stream(s_, {i, c.generation});
  }
  // Woken, but every queued connection was reset before it could be accepted: that is
  // ECONNABORTED (try again), not a cancellation. Reporting canceled here made accept loops
  // that stop on cancellation (http::serve) stop for good.
  if (w_.canceled || t_.requested())
    return std::unexpected(io::error::canceled);
  return std::unexpected(io::error::connection_aborted);
}

// --- connect
// -----------------------------------------------------------------------------------------------

stack::connect_awaiter::~connect_awaiter() {
  stack::unregister_waiter(w_);
  // Abandoned or failed before completion: drop the half-open connection.
  if (auto* c = s_->conn(id_); c && c->connecting) {
    c->connecting = false;
    if (!c->attached) {
      c->c.abort();
      s_->flush_conn(*c);
      s_->after_change(*c);
    }
  }
}

bool stack::connect_awaiter::await_ready() noexcept {
  if (!s_->cfg_.ip.configured()) {
    early_ = io::error::network_unreachable;
    return true;
  }
  // RFC 9293 MUST-46: no connection to a broadcast or multicast address.
  const io::ipv4_address a = to_.address();
  if (a.is_any() || a.is_broadcast() || a.is_multicast() || a == s_->cfg_.ip.subnet_broadcast() ||
      to_.port() == 0) {
    early_ = io::error::invalid_argument;
    return true;
  }
  auto idx = s_->alloc_conn(false, to_.address());
  const std::uint16_t port = s_->ephemeral_port(to_);
  if (!idx || port == 0) {
    if (idx)
      s_->release_conn(s_->conns_[*idx]);
    early_ = io::error::no_buffer_space;
    return true;
  }
  auto& c = s_->conns_[*idx];
  id_ = {*idx, c.generation};
  c.local = {s_->cfg_.ip.address, port};
  c.remote = to_;
  s_->index_insert(c);
  c.connecting = true;
  c.c.set_path_mtu(s_->path_mtu(c.remote.address()));
  c.c.open_active(s_->make_isn(c.local, c.remote), s_->now());
  started_ = true;
  s_->flush_conn(c);
  return c.c.established_once() || c.c.finished();
}

bool stack::connect_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->conn(id_)->connector, h, t_);
}

io::result<tcp_stream> stack::connect_awaiter::await_resume() noexcept {
  if (!started_)
    return std::unexpected(early_);
  auto* c = s_->conn(id_);
  if (!c)
    return std::unexpected(io::error::connection_aborted);
  c->connecting = false;
  if (c->c.established_once() && !c->c.error()) {
    c->attached = true;
    return tcp_stream(s_, id_);
  }
  if (!c->c.finished())
    c->c.abort();
  s_->flush_conn(*c);
  s_->after_change(*c);
  if (w_.canceled)
    return std::unexpected(io::error::canceled);
  return std::unexpected(c->c.error().value_or(io::error::connection_refused));
}

// --- udp_socket
// ----------------------------------------------------------------------------------------------

void udp_socket::close() noexcept {
  if (!s_)
    return;
  if (auto* u = s_->udp(id_)) {
    s_->wake(u->reader);
    while (u->count) {
      u->queue[u->head].frame.reset();
      u->head = static_cast<std::uint8_t>((u->head + 1) % udp_queue);
      --u->count;
    }
    u->in_use = false;
  }
  s_ = nullptr;
}

io::ipv4_endpoint udp_socket::local_endpoint() const noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return u ? io::ipv4_endpoint{s_->cfg_.ip.address, u->port} : io::ipv4_endpoint{};
}

std::optional<udp_error> udp_socket::take_error() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u || !u->has_error)
    return std::nullopt;
  u->has_error = false;
  return u->error;
}

void udp_socket::set_ttl(std::uint8_t ttl) noexcept {
  if (auto* u = s_ ? s_->udp(id_) : nullptr)
    u->ttl = ttl;
}

udp_socket::send_awaiter udp_socket::send_to(vtr::lease l, io::ipv4_endpoint to,
                                             io::cancel_token) noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u)
    return {{std::unexpected(io::error::closed), std::move(l)}};
  const std::size_t n = l.size();
  // DF is set on everything sent: a datagram larger than the path MTU (RFC 1191; the
  // interface MTU for broadcast and multicast) would only be dropped on the way.
  const std::uint16_t mtu = to.address().is_broadcast() || to.address().is_multicast()
                                ? s_->caps_.mtu
                                : s_->path_mtu(to.address());
  if (n + udp::header_size + ip::header_size > mtu)
    return {{std::unexpected(io::error::message_too_long), std::move(l)}};
  if (!to.address().is_broadcast() && !to.address().is_multicast() &&
      s_->cfg_.ip.next_hop(to.address()).is_any())
    return {{std::unexpected(io::error::network_unreachable), std::move(l)}};
  vtr::lease f = s_->begin_ipv4(udp::header_size + n);
  if (f.empty())
    return {{std::unexpected(io::error::no_buffer_space), std::move(l)}};
  auto seg = f.append(static_cast<std::uint32_t>(udp::header_size + n));
  std::memcpy(seg.data() + udp::header_size, l.bytes().data(), n);
  const io::ipv4_address src = s_->cfg_.ip.address;
  udp::finish(seg, u->port, to.port(), src, to.address(), s_->caps_.tx_checksum_offload);
  const std::uint8_t ttl = u->ttl ? u->ttl : to.address().is_multicast() ? 1 : s_->cfg_.ttl;
  s_->finish_ipv4(f, ip::proto::udp, src, to.address(), ttl);
  s_->send_ipv4(std::move(f), to.address());
  return {{n, std::move(l)}};
}

udp_socket::receive_awaiter::~receive_awaiter() { stack::unregister_waiter(w_); }

bool udp_socket::receive_awaiter::await_ready() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  return !u || u->count > 0;
}

bool udp_socket::receive_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
  return s_->register_waiter(w_, s_->udp(id_)->reader, h, t_);
}

io::completion<io::datagram_info<>> udp_socket::receive_awaiter::await_resume() noexcept {
  auto* u = s_ ? s_->udp(id_) : nullptr;
  if (!u)
    return {std::unexpected(io::error::closed), std::move(l_)};
  if (u->count == 0)
    return {std::unexpected(w_.canceled ? io::error::canceled : io::error::closed), std::move(l_)};
  auto& d = u->queue[u->head];
  u->head = static_cast<std::uint8_t>((u->head + 1) % udp_queue);
  --u->count;
  io::datagram_info<> info;
  const auto src = d.frame.bytes();
  const auto room = l_.tailroom();
  info.truncated = src.size() > room;
  info.size = info.truncated ? room : src.size();
  std::memcpy(l_.spare().data(), src.data(), info.size);
  l_.commit(static_cast<std::uint32_t>(info.size));
  info.source = d.source;
  info.destination = d.destination;
  d.frame.reset();
  return {info, std::move(l_)};
}

} // namespace vtr::net
