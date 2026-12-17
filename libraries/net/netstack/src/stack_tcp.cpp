// The stack's TCP connection slots: allocation and reclaim, ISNs and ephemeral ports,
// output, wakeups, the connection index and the timer heap (split from stack.cpp).
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

tcp::config stack::tcp_config_for(io::ipv4_address peer) const noexcept {
  // A window above 64 KiB off the local link only with PAWS: at hundreds of MB/s a scaled
  // window lets the sequence space wrap within a segment's possible lifetime, and an old
  // duplicate could be accepted. On the local link the wrap time is far above any delay
  // a frame can see. With timestamps built in, scaling is offered to every peer and the
  // window stays at 64 KiB off-link unless timestamps are negotiated; without them, no
  // scaling off-link (decision 0042).
  tcp::config tc = cfg_.tcp;
  // The MSS we offer fits the interface MTU (option 26 may lower it below the device's).
  tc.mss = std::min<std::uint16_t>(tc.mss, static_cast<std::uint16_t>(caps_.mtu - 40));
#if VTR_TCP_TIMESTAMPS
  tc.scaled_window_needs_timestamps = !cfg_.ip.on_link(peer);
#else
  tc.window_scaling = tc.window_scaling && cfg_.ip.on_link(peer);
#endif
  return tc;
}

std::optional<std::uint32_t> stack::alloc_conn(bool for_syn, io::ipv4_address peer,
                                               bool evict) noexcept {
  auto idx = alloc_conn(for_syn, tcp_config_for(peer), evict);
  if (idx) // the interface's limit, above any floor of TCP's (its 64 bytes with timestamps)
    conns_[*idx].c.set_link_mtu(caps_.mtu);
  return idx;
}

std::optional<std::uint32_t> stack::alloc_conn(bool for_syn, const tcp::config& tc,
                                               bool evict) noexcept {
  // The lowest free slot (its generation advanced), from a new chunk when the held ones are
  // full; none when every slot of the limit is taken or the page source refused the chunk.
  if (const auto taken = conns_.acquire()) {
    const std::uint32_t i = *taken;
    auto& c = conns_[i];
    c.index = i;
    c.in_use = true;
    c.attached = false;
    c.queued = false;
    c.connecting = false;
    c.output_blocked = false;
    c.ttl = 0;
    c.v6 = false;
    c.listener = -1;
    const std::size_t per = std::size_t{cfg_.tcp_rx_buffer} + cfg_.tcp_tx_buffer;
    auto mem = tcp_memory_.subspan(i * per, per);
    c.c.reset(mem.first(cfg_.tcp_rx_buffer), mem.subspan(cfg_.tcp_rx_buffer), tc, &challenge_);
    c.opened = clock_.now();
    return i;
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
        return alloc_conn(for_syn, tc, evict);
      }
  // A connection whose peer has stopped acknowledging what we sent: our data or FIN has
  // timed out at least once (the count is cleared when the peer acknowledges something
  // new), or the peer has closed its window on data we hold.
  auto stalled = [](const conn_slot& c) noexcept {
    return c.c.timeouts_in_a_row() > 0 || (c.c.send_window() == 0 && c.c.unsent_or_unacked() > 0);
  };
  // With SYN cookies on, a SYN that finds no slot gets a cookie (no state, no cost): it
  // resets nothing and evicts nothing (M4RR-2). The cookie's ACK, which proves a real
  // peer, takes a slot by the steps below.
  if (!evict)
    return std::nullopt;
  // Closed by the application (no handle, not in a backlog, not connecting), in a closing
  // state with data or a FIN outstanding (FIN-WAIT-1, CLOSING, LAST-ACK), and either
  // - its peer has stopped acknowledging: the data or FIN has timed out at least once
  //   (the count is cleared when the peer acknowledges something new), or a zero-window
  //   probe went unanswered. A zero window whose probes are answered is not enough: the
  //   connection may stay open as long as the peer answers (RFC 9293 MUST-37, M4RR-3);
  // - or it has been closed longer than the application's drain limit
  //   (stack_config::tcp_orphan_drain_limit, decision 0065): the application has
  //   authorized the ABORT once the limit has passed and the slot is needed, however the
  //   peer is behaving (a slow reader that acknowledges a few bytes at a time, M4RR-1).
  // `opened` is the time the application closed it (detach_conn).
  const time::instant now = clock_.now();
  auto peer_silent = [](const conn_slot& c) noexcept {
    return c.c.timeouts_in_a_row() > 0 || c.c.probes_unanswered() > 1;
  };
  auto stuck_orphan = [&](const conn_slot& c) noexcept {
    if (!c.in_use || c.attached || c.queued || c.connecting)
      return false;
    const auto st = c.c.current();
    return (st == tcp::state::fin_wait_1 || st == tcp::state::closing ||
            st == tcp::state::last_ack) &&
           (peer_silent(c) || c.opened + cfg_.tcp_orphan_drain_limit <= now);
  };
  // Then such a connection is reset (decision 0064; the ABORT, RFC 9293 3.10.5) and the
  // slot reused: the one that has timed out most often, the longest closed on a tie. Its
  // peer may have vanished (crashed, unplugged, or an attacker dropping its own ACKs), and
  // its retransmissions would hold the slot for minutes. Retransmission limits are
  // unchanged for connections that are not in the way (RFC 9293 R2).
  conn_slot* orphan = nullptr;
  for (auto& c : conns_)
    if (stuck_orphan(c) &&
        (!orphan || c.c.timeouts_in_a_row() > orphan->c.timeouts_in_a_row() ||
         (c.c.timeouts_in_a_row() == orphan->c.timeouts_in_a_row() && c.opened < orphan->opened)))
      orphan = &c;
  if (orphan) {
    ++stats_.tcp_orphans_reset;
    orphan->c.abort(); // the RST, if a frame is free (the peer may never see it anyway)
    flush_conn(*orphan);
    after_change(*orphan); // closed, detached: released
    if (!orphan->in_use)
      return alloc_conn(for_syn, tc, evict);
  }
  // A SYN is dropped (its client retransmits it, as when a backlog is full) while
  // connections are draining: they free their slots within a round trip or a scheduling
  // pass (an application that has yet to see EOF and close), and evicting a handshake
  // instead would reset a client that did nothing wrong. A wave of clients that close and
  // reconnect together meets this; a SYN flood does not, and meets eviction. A connection
  // whose peer has stopped acknowledging is not draining (stalled(): its data or FIN has
  // timed out, or the peer has closed its window on it): it waits on the retransmission or
  // persist timer for as long as the peer allows (minutes), and must not switch eviction
  // off meanwhile. (Closed ones whose peer went silent were reset above; a closed one held
  // by a zero window whose peer answers the probes stays, MUST-37.)
  if (for_syn)
    for (auto& c : conns_)
      if (c.in_use) {
        const auto st = c.c.current();
        if (!stalled(c) && (st == tcp::state::fin_wait_1 || st == tcp::state::fin_wait_2 ||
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
  return alloc_conn(for_syn, tc);
}

stack::conn_slot* stack::conn(handle_id id) noexcept {
  // A stale handle's slot may be in a chunk given back (find: null, as for no handle) or
  // taken again: the generations outlive the chunks, so its generation has moved on.
  conn_slot* c = conns_.find(id.index);
  return c != nullptr && conns_.generation(id.index) == id.generation && c->in_use ? c : nullptr;
}

tcp::seq stack::make_isn(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept {
  // RFC 6528: ISN = M + F(localip, localport, remoteip, remoteport, secretkey), with M a
  // 4-microsecond timer and F SipHash-2-4 under a key from the platform entropy source.
  const std::uint64_t w[2] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port()};
  const std::uint64_t h = random::siphash24_words(isn_key_, w);
  return {static_cast<std::uint32_t>(h) + static_cast<std::uint32_t>(clock_.now().ns / 4000)};
}

tcp::seq stack::make_cookie(io::ipv4_endpoint local, io::ipv4_endpoint remote, tcp::seq client_isn,
                            std::uint8_t mss_index) noexcept {
  const auto period = static_cast<std::uint32_t>(clock_.now().ns / cookie_period_ns) & 31;
  return make_cookie_at(local, remote, client_isn, mss_index, period);
}

tcp::seq stack::make_cookie_at(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                               tcp::seq client_isn, std::uint8_t mss_index,
                               std::uint32_t period) noexcept {
  const std::uint64_t w[3] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port(),
                              cookie_word(period, mss_index, client_isn.v)};
  return {cookie_value(period, mss_index, random::siphash24_words(cookie_key_, w))};
}

std::optional<std::uint8_t> stack::check_cookie(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                                                tcp::seq client_isn, tcp::seq cookie) noexcept {
  if (!cookie_fresh(cookie.v, clock_.now().ns))
    return std::nullopt;
  const auto mss_index = static_cast<std::uint8_t>((cookie.v >> cookie_mss_shift) & 7);
  if (make_cookie_at(local, remote, client_isn, mss_index, cookie.v >> cookie_period_shift) !=
      cookie)
    return std::nullopt;
  return mss_index;
}

std::uint32_t stack::make_ts_offset(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept {
  // RFC 7323 7.1: the timestamp clock's offset from the same keyed hash of the four-tuple
  // as the ISN (its other half), so timestamps reveal neither the uptime nor anything
  // shared between connections.
  const std::uint64_t w[2] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port()};
  return static_cast<std::uint32_t>(random::siphash24_words(isn_key_, w) >> 32);
}

bool stack::other_share(std::uint16_t port) const noexcept {
  return cfg_.flow_shares > 1 && port >= ephemeral_min &&
         port % cfg_.flow_shares != cfg_.flow_share;
}

std::uint16_t stack::ephemeral_port(io::ipv4_endpoint to) noexcept {
  // RFC 6056 3.3.3 (algorithm 3): offset = F(local address, remote address, remote port,
  // secret); try min + (offset + counter) % count, counter advancing on every attempt.
  // Without a peer (`udp_bind(0)`: a DNS query's socket) the keyed offset would be the same
  // for every port, so consecutive ones would follow each other: there the offset is drawn
  // from the generator for each port instead (algorithm 1, 3.3.1; RFC 5452 10).
  const std::uint64_t w[2] = {std::uint64_t{cfg_.ip.address.value} << 32 | to.address().value,
                              to.port()};
  const auto offset = to == io::ipv4_endpoint{}
                          ? rng_.next32()
                          : static_cast<std::uint32_t>(random::siphash24_words(port_key_, w));
  for (unsigned tries = 0; tries < ephemeral_count; ++tries) {
    const auto p =
        static_cast<std::uint16_t>(ephemeral_min + (offset + port_counter_++) % ephemeral_count);
    if (other_share(p))
      continue; // another core's share (flow steering): its replies would go there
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
  if (c.v6) { // only set where the hook is (an IPv6 stack with TCP)
    hooks_->v6_tcp_flush(*this, c);
    return;
  }
  const time::instant now = clock_.now();
  for (;;) {
    if (tx_retry_at_ != time::instant::max()) {
      c.output_blocked = true; // anything it has waits for the retry
      break;
    }
    // A frame for several segments when the device cuts them and the next hop is known
    // (such a frame cannot wait for address resolution).
    const io::ipv4_address dst = c.remote.address();
    const bool segmentable = caps_.tso_max_frame != 0 && tso_pool_ && !dst.is_multicast() &&
                             !dst.is_broadcast() && arp_.resolved(next_hop(dst));
    std::uint32_t burst = 0;
    vtr::lease f = new_tcp_frame(segmentable, ethernet::header_size + ip::header_size + 60, burst);
    if (f.empty()) {
      block_output(c, now);
      break;
    }
    auto o = c.c.next_output(now, burst);
    if (!o)
      break; // the frame goes back to the pool
    o->seg.source_port = c.local.port();
    o->seg.destination_port = c.remote.port();
    const std::size_t hl = tcp::header_length(o->seg);
    VTR_ASSERT(ethernet::header_size + ip::header_size + hl + o->payload_length <=
               std::max<std::size_t>(max_frame, f.capacity()));
    f.clear(static_cast<std::uint32_t>(ethernet::header_size + ip::header_size));
    auto seg = f.append(static_cast<std::uint32_t>(hl + o->payload_length));
    c.c.copy_payload(*o, seg.subspan(hl));
    tcp::write(seg, o->seg, c.local.address(), c.remote.address(), caps_.tx_checksum_offload);
#if VTR_TCP_ECN
    const std::uint8_t ecn = o->seg.ecn;
#else
    const std::uint8_t ecn = 0;
#endif
    finish_ipv4(f, ip::proto::tcp, c.local.address(), c.remote.address(), c.ttl ? c.ttl : cfg_.ttl,
                ecn);
    if (!send_ipv4(std::move(f), c.remote.address(), o->segment_size)) {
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
      l.backlog[(l.head + l.count) % accept_backlog] = c.index;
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
    if (c.in_use && c.listener == static_cast<std::int32_t>(li) && !c.queued && !c.attached &&
        c.c.established_once() && !c.c.finished()) {
      l.backlog[(l.head + l.count) % accept_backlog] = c.index;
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
  VTR_ASSERT(c.in_use); // released once: its chunk counts its taken slots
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
  // The slot stays where it is until trim, which the next poll runs when this left a
  // second chunk wholly free: callers walking the slots may go on past it.
  conns_.release(c.index);
  if (conns_.trim_due())
    note_deadline(time::instant{});
}

std::uint32_t stack::index_hash(io::ipv4_endpoint local, io::ipv4_endpoint remote) const noexcept {
  const std::uint64_t w[2] = {std::uint64_t{local.address().value} << 32 | remote.address().value,
                              std::uint64_t{local.port()} << 16 | remote.port()};
  return static_cast<std::uint32_t>(random::siphash24_words(index_key_, w));
}

void stack::index_insert(conn_slot& c) noexcept {
  if (!c.indexed)
    index_insert_at(c, index_hash(c.local, c.remote));
}

void stack::index_insert_at(conn_slot& c, std::uint32_t tag) noexcept {
  if (c.indexed)
    return;
  c.index_tag = tag;
  const std::size_t mask = conn_index_.size() - 1;
  std::size_t i = tag & mask;
  while (conn_index_[i].slot >= 0)
    i = (i + 1) & mask; // never full: twice as many buckets as slots
  conn_index_[i] = {static_cast<std::int32_t>(c.index), tag};
  c.indexed = true;
}

void stack::index_erase(conn_slot& c) noexcept {
  if (!c.indexed)
    return;
  c.indexed = false;
  const auto me = static_cast<std::int32_t>(c.index);
  const std::size_t mask = conn_index_.size() - 1;
  std::size_t i = c.index_tag & mask;
  while (conn_index_[i].slot != me)
    i = (i + 1) & mask;
  // Backward-shift deletion: move later entries of the run into the hole when their home
  // bucket allows it, so lookups never need tombstones.
  for (std::size_t j = (i + 1) & mask; conn_index_[j].slot >= 0; j = (j + 1) & mask) {
    const std::size_t home = conn_index_[j].tag & mask;
    // Movable if home is not in the cyclic range (i, j].
    const bool in_range = i <= j ? (home > i && home <= j) : (home > i || home <= j);
    if (!in_range) {
      conn_index_[i] = conn_index_[j];
      i = j;
    }
  }
  conn_index_[i] = {};
}

stack::conn_slot* stack::find_conn(io::ipv4_endpoint local, io::ipv4_endpoint remote,
                                   bool finished_too) noexcept {
  // Reached only through the TCP hooks: the index has buckets. An indexed slot is in use
  // (release_conn takes it out first).
  const std::uint32_t tag = index_hash(local, remote);
  const std::size_t mask = conn_index_.size() - 1;
  for (std::size_t i = tag & mask; conn_index_[i].slot >= 0; i = (i + 1) & mask) {
    if (conn_index_[i].tag != tag)
      continue; // another four-tuple: its slot is not read
    auto& c = conns_[static_cast<std::uint32_t>(conn_index_[i].slot)];
    if (!c.v6 && c.local == local && c.remote == remote && (finished_too || !c.c.finished()))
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
    c.heap_pos = static_cast<std::int32_t>(heap_size_);
    timer_heap_[heap_size_++] = &c;
    heap_up(static_cast<std::size_t>(c.heap_pos));
    return;
  }
  const auto pos = static_cast<std::size_t>(c.heap_pos);
  if (t == time::instant::max()) { // remove: move the last entry here and restore order
    const std::size_t last = --heap_size_;
    c.heap_pos = -1;
    if (pos != last) {
      conn_slot* moved = timer_heap_[last];
      timer_heap_[pos] = moved;
      moved->heap_pos = static_cast<std::int32_t>(pos);
      heap_up(pos);
      heap_down(static_cast<std::size_t>(moved->heap_pos));
    }
    return;
  }
  heap_up(pos);
  heap_down(static_cast<std::size_t>(c.heap_pos));
}

void stack::heap_swap(std::size_t a, std::size_t b) noexcept {
  std::swap(timer_heap_[a], timer_heap_[b]);
  timer_heap_[a]->heap_pos = static_cast<std::int32_t>(a);
  timer_heap_[b]->heap_pos = static_cast<std::int32_t>(b);
}

void stack::heap_up(std::size_t i) noexcept {
  while (i > 0) {
    const std::size_t parent = (i - 1) / 2;
    if (timer_heap_[parent]->timer_at <= timer_heap_[i]->timer_at)
      break;
    heap_swap(i, parent);
    i = parent;
  }
}

void stack::heap_down(std::size_t i) noexcept {
  for (;;) {
    const std::size_t l = 2 * i + 1, r = l + 1;
    std::size_t m = i;
    if (l < heap_size_ && timer_heap_[l]->timer_at < timer_heap_[m]->timer_at)
      m = l;
    if (r < heap_size_ && timer_heap_[r]->timer_at < timer_heap_[m]->timer_at)
      m = r;
    if (m == i)
      return;
    heap_swap(i, m);
    i = m;
  }
}

void stack::detach_conn(handle_id id, bool abortive) noexcept {
  conn_slot* c = conn(id);
  if (!c)
    return;
  c->attached = false;
  // The application's ABORT (RFC 9293 3.10.5), or a close with unread data (3.10.4, RFC
  // 2525 2.17): a reset.
  if ((abortive || c->c.readable_bytes() > 0) && !c->c.finished())
    c->c.abort();
  else {
    c->c.shutdown_write();
    c->c.orphan(clock_.now()); // a peer that never sends its FIN cannot hold the slot
    c->opened = clock_.now();  // from now on: when it was closed (the drain limit's start)
  }
  flush_conn(*c);
  after_change(*c);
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

} // namespace vtr::net
