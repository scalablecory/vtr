// The stack's core: construction, device attachment, wakeups, polling and timers, and the
// protocol hooks. The rest is split by section: stack_frames.cpp (output, ARP),
// stack_input.cpp (frames in, IPv4, reassembly), stack_protocols.cpp (ICMP, path MTU,
// UDP and TCP input), stack_igmp.cpp (IGMP), stack_tcp.cpp (connection slots), stack_streams.cpp
// (sockets, tcp_stream, tcp_listener, connect), stack_udp.cpp (udp_socket), stack_echo.cpp
// (ping), stack_tables.cpp (the tables' run). IPv6: stack_ipv6.cpp (addresses, input,
// ICMPv6, timers), stack_nd6.cpp (neighbor discovery), stack_mld6.cpp (MLD),
// stack_output6.cpp (output), stack_reasm6.cpp (reassembly), stack_udp6.cpp and
// stack_tcp6.cpp.
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

stack::stack(const stack_config& cfg, time::clock_ref clock, buffer_pool& tx_pool, tcp_pools tcp,
             const tables& t, const protocol_hooks& hooks) noexcept
    : cfg_(cfg), hooks_(&hooks), isn_key_(random::derive(cfg.secret, purpose_isn)),
      port_key_(random::derive(cfg.secret, purpose_port)),
      index_key_(random::derive(cfg.secret, purpose_index)),
      cookie_key_(random::derive(cfg.secret, purpose_cookie)), clock_(clock), pool_(&tx_pool),
      pending_(t.pending), conns_(t.conns), conn_index_(t.conn_index), timer_heap_(t.timer_heap),
      due_(t.due), lists_(t.lists), listeners_(t.listeners), udps_(t.udps), ports_(t.ports),
      groups_(t.groups), igmp_(t.igmp), rng_(random::derive(cfg.secret, purpose_rng)),
      reasm_(t.reasm), tcp_pools_(tcp), path_mtus_(t.path_mtus), routes_(t.routes) {
  VTR_ASSERT(cfg.ttl != 0); // RFC 1122 3.2.1.7: MUST NOT send a datagram with TTL 0
  // A share past the count would leave the stack no ephemeral port (review P9D-7).
  VTR_ASSERT(cfg.flow_shares >= 1 && cfg.flow_share < cfg.flow_shares);
  VTR_ASSERT(std::has_single_bit(conn_index_.size()) || conn_index_.empty());
  VTR_ASSERT(conn_index_.size() >= 2 * std::size_t{conns_.limit()} &&
             timer_heap_.size() == conns_.limit() && due_.size() == conns_.limit());
  icmp_tokens_ = std::uint64_t{cfg_.icmp_error_burst} * 1000;
  challenge_.jitter = [](void* ctx, std::uint32_t bound) noexcept {
    return static_cast<stack*>(ctx)->rng_.below(bound);
  };
  challenge_.jitter_ctx = this;
  challenge_.per_window = cfg_.challenge_acks_per_window;
  arp_ = ethernet::neighbor_cache<16>(cfg_.neighbors);
  challenge_.window = cfg_.challenge_ack_window;
  // Connections lease their buffers from the pools, which must hold buffers of the sizes.
  VTR_ASSERT(conns_.limit() == 0 || (tcp.rx != nullptr && tcp.tx != nullptr &&
                                     tcp.rx->buffer_size() >= cfg.tcp_rx_buffer &&
                                     tcp.tx->buffer_size() >= cfg.tcp_tx_buffer));
  if (cfg_.tcp.mss > 1460)
    cfg_.tcp.mss = 1460;
}

stack::~stack() {
  // Sockets must be closed and operations finished first; queued wakeups are dropped.
  while (auto* w = wake_list_.pop_front())
    (void)w;
  destroy_tables(); // their run goes back after this (protocol_stack)
}

void stack::attach(transmit_fn fn, void* ctx, io::packet_capabilities caps,
                   const card_calls* calls) noexcept {
  card_ = {fn, ctx, calls};
  caps_ = caps;
  if (caps_.mtu < 576)
    caps_.mtu = 576;
  // A frame holds 1514 bytes: a larger device MTU (jumbo frames) is not used.
  if (caps_.mtu > max_frame - ethernet::header_size)
    caps_.mtu = static_cast<std::uint16_t>(max_frame - ethernet::header_size);
  device_mtu_ = caps_.mtu;
  // Segmentation needs the device to complete checksums; a frame past 65,535 bytes of IP
  // packet cannot say its length.
  if (!caps_.tx_checksum_offload)
    caps_.tso_max_frame = 0;
  caps_.tso_max_frame =
      std::min<std::uint32_t>(caps_.tso_max_frame, ethernet::header_size + 65535u);
  const auto mss = static_cast<std::uint16_t>(caps_.mtu - 40);
  if (cfg_.tcp.mss > mss)
    cfg_.tcp.mss = mss;
  if (hooks_->v6_start)
    hooks_->v6_start(*this);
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

bool stack::poll() noexcept { return hooks_->poll(*this); }

// poll() of a stack with TCP, which also ends the turns, and of one without.
template <bool Tcp>
bool stack::hook_poll(stack& s) noexcept {
  bool progress = false;
  // What was written since the last poll goes before the timers, which can take long.
  if constexpr (Tcp) {
    if (s.in_turn()) {
      s.end_turn();
      progress = true;
    }
  }
  const time::instant now = s.clock_.now();
  if (now >= s.next_deadline_) {
    s.service_timers(now);
    progress = true;
  }
  // Resume everything queued so far; wakeups queued while resuming wait for the next poll.
  intrusive_list<wait_node, wake_hook> batch;
  while (auto* w = s.wake_list_.pop_front())
    batch.push_back(*w);
  [[maybe_unused]] unsigned resumed = 0;
  while (auto* w = batch.pop_front()) {
    progress = true;
    w->handle.resume();
    // A long batch is several turns: its first answers don't wait for its last.
    if constexpr (Tcp) {
      if (++resumed % detail::turn_resumptions == 0 && s.in_turn())
        s.end_turn();
    }
  }
  if constexpr (Tcp) {
    if (s.in_turn())
      s.end_turn();
  }
  return progress;
}
template bool stack::hook_poll<false>(stack&) noexcept;
template bool stack::hook_poll<true>(stack&) noexcept;

time::instant stack::next_deadline() const noexcept {
  return wake_list_.empty() && !in_turn() ? next_deadline_ : time::instant{};
}

void stack::recompute_deadline() noexcept {
  time::instant t = arp_.next_deadline();
  if (heap_size_ > 0)
    t = std::min(t, timer_heap_[0]->timer_at);
  for (auto& r : reasm_)
    t = std::min(t, r.deadline);
  if (igmp_)
    t = std::min(t, igmp_->due);
  for (const auto& p : path_mtus_)
    if (p.mtu != 0)
      t = std::min(t, p.expires);
  if (hooks_->v6_deadline)
    t = std::min(t, hooks_->v6_deadline(*this));
  next_deadline_ = std::min({t, announce_at_, tx_retry_at_, rx_retry_at_});
}

void stack::retry_output() noexcept {
  if (tx_retry_at_ == time::instant::max())
    return;
  tx_retry_at_ = clock_.now();
  tx_retry_backoff_ =
      detail::tx_retry_delay / 2; // the retry doubles it, should it be blocked again
  note_deadline(tx_retry_at_);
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
  if (igmp_ && igmp_->service)
    igmp_->service(*this, now);
  if (hooks_->v6_service)
    hooks_->v6_service(*this, now);
  recompute_deadline();
}

// --- protocol hooks (stack_limits: only the protocols a composition has slots for) ---------

void stack::hook_tcp_timers(stack& s, time::instant now) noexcept {
  s.conns_.trim(); // wholly free chunks but one go back (release_conn made the poll due)
  s.service_connections(now);
}
void stack::hook_tcp_retry_output(stack& s) noexcept { s.retry_blocked_output(); }
void stack::hook_tcp_input(stack& s, const ip::parsed& pk) noexcept { s.on_tcp(pk); }
void stack::hook_reasm_input(stack& s, const ip::parsed& pk) noexcept { s.on_fragment(pk); }
void stack::hook_reasm_expire(stack& s, time::instant now) noexcept { s.expire_reassembly(now); }

void stack::hook_tcp_abort_all(stack& s) noexcept {
  // The IPv4 address was lost (lose_address): its connections, IPv4 and IPv4-mapped ones.
  // IPv6 connections use their own addresses, which stay.
  for (auto& c : s.conns_) {
    if (!c.in_use || c.v6 || c.c.finished())
      continue;
    c.c.abort();
    s.flush_conn(c);
    s.after_change(c);
  }
}

void stack::service_connections(time::instant now) noexcept {
  // Take the due connections off the heap first, so each runs its timer once per pass.
  std::size_t n = 0;
  while (heap_size_ > 0 && timer_heap_[0]->timer_at <= now) {
    due_[n++] = timer_heap_[0]->index;
    set_timer(*timer_heap_[0], time::instant::max()); // removes it
  }
  for (std::size_t i = 0; i < n; ++i) {
    auto& c = conns_[due_[i]];
    if (!c.in_use)
      continue;
    const unsigned before = c.c.timeouts_in_a_row();
    c.c.on_timer(now);
    // R1 (RFC 9293 MUST-20, RFC 1122 4.2.3.5: at least 3 retransmissions): advise IP that
    // the path may be broken, so the next hop is resolved again.
    // An IPv6 connection's advice goes to IPv6 (its slot's addresses are not IPv4 ones).
    if (before < tcp_r1 && c.c.timeouts_in_a_row() >= tcp_r1) {
      if (c.v6)
        hooks_->v6_tcp_path_advice(*this, c, false, now);
      else
        arp_.suspect(next_hop(c.remote.address()), now);
    }
    if (c.c.take_mss_reduction()) { // a black hole: every connection to it shares the estimate
      ++stats_.path_mtu_black_holes;
      if (c.v6) // runs after_change on each connection, as lower_path_mtu
        hooks_->v6_tcp_path_advice(*this, c, true, now);
      else
        lower_path_mtu(c.remote.address(), 576, now);
      if (!c.in_use)
        continue;
    }
    flush_conn(c);
    after_change(c);
  }
}

} // namespace vtr::net
