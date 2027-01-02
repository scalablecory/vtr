// The stack's TCP connection slots: allocation and reclaim, ISNs and ephemeral ports,
// output, wakeups, the connection index and the timer heap (split from stack.cpp).
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

using namespace detail;
using namespace internal;

namespace {
template <class Slot>
slot_kind kind_of(const Slot& c, std::uint8_t& out_silent) noexcept; // below classify

// `bytes`, copied into pages of their own. The lease's context is their end, which gives the
// size back.
vtr::lease copy_in_pages(std::span<const std::byte> bytes) noexcept {
  auto* const room = static_cast<std::byte*>(alloc::pages::allocate(bytes.size()));
  __builtin_memcpy(room, bytes.data(), bytes.size());
  const auto give_back = [](void* end, std::byte* storage) noexcept {
    const auto size = static_cast<std::size_t>(static_cast<std::byte*>(end) - storage);
    alloc::pages::deallocate(storage, size);
  };
  return {room, static_cast<std::uint32_t>(bytes.size()), give_back, room + bytes.size()};
}
} // namespace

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

std::optional<std::uint32_t> stack::alloc_conn(std::int32_t listener, io::ipv4_address peer,
                                               bool evict) noexcept {
  auto idx = alloc_conn(listener, tcp_config_for(peer), evict);
  if (idx) // the interface's limit, above any floor of TCP's (its 64 bytes with timestamps)
    conns_[*idx].c.set_link_mtu(caps_.mtu);
  return idx;
}

std::optional<std::uint32_t> stack::alloc_conn(std::int32_t listener, const tcp::config& tc,
                                               bool evict) noexcept {
  auto idx = free_conn(tc);
  if (!idx && make_room(listener, evict))
    idx = free_conn(tc); // the room's own slot and buffers
  return idx;
}

std::optional<std::uint32_t> stack::free_conn(const tcp::config& tc) noexcept {
  // The lowest free slot (its generation advanced), from a new chunk when the held ones are
  // full; none when every slot of the limit is taken or the page source refused the chunk.
  const auto taken = conns_.acquire();
  if (!taken)
    return std::nullopt;
  const std::uint32_t i = *taken;
  auto& c = conns_[i];
  c.index = i;
  c.in_use = true;
  c.attached = false;
  c.connecting = false;
  c.output = output_list::none;
  c.ttl = 0;
  c.v6 = false;
  c.listener = -1;
  c.c.reset(*tcp_pools_.rx, std::size_t{cfg_.tcp_tx_buffer}, tc, &challenge_);
  c.opened = clock_.now();
  return i;
}

bool stack::make_room(std::int32_t listener, bool evict) noexcept {
  if (lists_ == nullptr)
    return false; // a stack without TCP (an open on it)
  slot_lists<conn_slot>& lists = *lists_;
  // First a closed-by-the-application connection that has nothing left to deliver: TIME-WAIT,
  // then one whose data the peer has all acknowledged and that waits only on FINs (FIN-WAIT-2,
  // or LAST-ACK and CLOSING after the peer's FIN). Clients that close and reconnect at once (an
  // HTTP server closing keep-alive connections after N requests) find their old connections in
  // these states. The candidates are in the stack's lists (classify): nothing walks the table.
  while (conn_slot* c =
             lists.time_wait.front() ? lists.time_wait.front() : lists.fin_done.front()) {
    std::uint8_t silent = 0;
    if (kind_of(*c, silent) == c->kind) {
      release_conn(*c);
      return true;
    }
    classify(*c); // changed with no after_change since: moved, then the lists again
  }
  // With SYN cookies on, a SYN that finds no slot gets a cookie (no state, no cost): it
  // resets nothing and evicts nothing (M4RR-2). The cookie's ACK, which proves a real
  // peer, takes a slot by the steps below.
  if (!evict)
    return false;
  // Then a stuck orphan (stuck_orphan) is reset (decision 0064; the ABORT, RFC 9293
  // 3.10.5) and the slot reused. Its peer may have vanished (crashed, unplugged, or an
  // attacker dropping its own ACKs), and its retransmissions would hold the slot for
  // minutes. Retransmission limits are unchanged for connections that are not in the way
  // (RFC 9293 R2).
  const time::instant now = clock_.now();
  if (conn_slot* orphan = stuck_orphan(now)) {
    ++stats_.tcp_orphans_reset;
    orphan->c.abort(); // the RST, if a frame is free (the peer may never see it anyway)
    flush_conn(*orphan);
    after_change(*orphan); // closed, detached: released
    if (!orphan->in_use)
      return true;
  }
  // A SYN is dropped (its client retransmits it) while connections are draining: they free their
  // slots within a round trip or a scheduling pass (an application that has yet to see EOF and
  // close), and evicting a handshake instead would reset a client that did nothing wrong. A wave of
  // clients that close and reconnect together meets this; a SYN flood does not, and meets eviction.
  // A connection whose peer has stopped acknowledging is not draining (stalled(): its data or FIN
  // has timed out, or the peer has closed its window on it): it waits on the retransmission or
  // persist timer for as long as the peer allows (minutes), and must not switch eviction off
  // meanwhile. (Closed ones whose peer went silent were reset above; a closed one held by a zero
  // window whose peer answers the probes stays, MUST-37.)
  if (listener >= 0 && lists.draining > 0)
    return false;
  // Else evict the oldest half-open (SYN-RECEIVED, not yet accepted) connection, silently:
  // its peer gets a reset if it ever completes. Under a SYN flood the flood's own entries
  // are the oldest, so a legitimate client (or an outgoing connect) still gets a slot, and
  // has as many new SYNs' time to complete its handshake as there are slots.
  if (conn_slot* oldest = lists.half_open.front()) {
    ++stats_.tcp_syn_evicted;
    release_conn(*oldest);
    return true;
  }
  // Last, a port whose program does not accept must not hold the places of the others: the
  // longest waiting connection of the listener with the most is reset, if more wait there than
  // at the newcomer's own. (Within one listener it would only trade a client about to be served
  // for another.) A connection that somebody accepted or opened is never taken.
  const listener_slot* most = nullptr;
  std::size_t waiting =
      listener < 0 ? 0 : listeners_[static_cast<std::size_t>(listener)].waiting.size();
  for (const listener_slot& other : listeners_)
    if (other.waiting.size() > waiting) {
      waiting = other.waiting.size();
      most = &other;
    }
  if (most == nullptr)
    return false;
  conn_slot& oldest = *most->waiting.front();
  ++stats_.tcp_syn_evicted;
  oldest.c.abort();
  flush_conn(oldest);
  after_change(oldest); // finished and nobody's: released
  return !oldest.in_use;
}

namespace {
bool closing_state(tcp::state st) noexcept {
  return st == tcp::state::fin_wait_1 || st == tcp::state::fin_wait_2 ||
         st == tcp::state::closing || st == tcp::state::last_ack || st == tcp::state::time_wait;
}
// A connection whose peer has stopped acknowledging what we sent: our data or FIN has
// timed out at least once (the count is cleared when the peer acknowledges something
// new), or the peer has closed its window on data we hold.
bool stalled(const tcp::connection& k) noexcept {
  return k.timeouts_in_a_row() > 0 || (k.send_window() == 0 && k.unsent_or_unacked() > 0);
}
// Its data or FIN has timed out at least once, or a zero-window probe went unanswered. A
// zero window whose probes are answered is not enough: the connection may stay open as
// long as the peer answers (RFC 9293 MUST-37, M4RR-3).
bool peer_silent(const tcp::connection& k) noexcept {
  return k.timeouts_in_a_row() > 0 || k.probes_unanswered() > 1;
}

// The kind list `c` belongs in now, and its silent list in `out_silent` (none:
// silent_lists). A template only to name the stack's private slot type.
template <class Slot>
slot_kind kind_of(const Slot& c, std::uint8_t& out_silent) noexcept {
  out_silent = silent_lists;
  if (!c.in_use || c.attached)
    return slot_kind::none;
  const tcp::connection& k = c.c;
  switch (k.current()) {
  case tcp::state::time_wait:
    return slot_kind::time_wait;
  case tcp::state::fin_wait_2:
  case tcp::state::last_ack:
  case tcp::state::closing:
  case tcp::state::fin_wait_1:
    // Closed by the application with nothing left to deliver: reclaimed at a full table.
    if (k.current() != tcp::state::fin_wait_1 && k.unsent_or_unacked() == 0)
      return slot_kind::fin_done;
    if (c.connecting || k.current() == tcp::state::fin_wait_2)
      return slot_kind::none;
    // An orphan with data or a FIN outstanding, listed by when it was closed, and by its
    // timeouts in a row while its peer is silent.
    if (peer_silent(k)) {
      const unsigned t = k.timeouts_in_a_row();
      out_silent = static_cast<std::uint8_t>(t < silent_lists ? t : silent_lists - 1);
    }
    return slot_kind::orphan;
  case tcp::state::syn_received:
    return slot_kind::half_open;
  default:
    return c.listener >= 0 && k.established_once() && !k.finished() // for accept() to take
               ? slot_kind::waiting
               : slot_kind::none;
  }
}
} // namespace

void stack::classify(conn_slot& c) noexcept {
  const bool closing = c.in_use && closing_state(c.c.current());
  // The common case (an open connection with a handle) in a few loads: in no list.
  if (!closing && c.attached && c.kind == slot_kind::none && !c.draining)
    return;
  slot_lists<conn_slot>& lists = *lists_;
  // Draining: closing while its peer still answers (alloc_conn drops a SYN meanwhile).
  const bool draining = closing && !stalled(c.c);
  if (draining != c.draining) {
    c.draining = draining;
    lists.draining += draining ? 1 : std::size_t(-1);
  }
  std::uint8_t silent = 0;
  const slot_kind kind = kind_of(c, silent);
  if (kind != c.kind) {
    if (c.kind == slot_kind::waiting)
      listeners_[static_cast<std::size_t>(c.listener)].waiting.erase(c);
    else if (c.kind != slot_kind::none)
      (c.kind == slot_kind::half_open   ? lists.half_open
       : c.kind == slot_kind::time_wait ? lists.time_wait
       : c.kind == slot_kind::fin_done  ? lists.fin_done
                                        : lists.orphans)
          .erase(c);
    c.kind = kind;
    switch (kind) {
    case slot_kind::half_open: // by `opened` (when taken), oldest first
    case slot_kind::orphan: {  // by `opened` (when closed), oldest first
      auto& list = kind == slot_kind::half_open ? lists.half_open : lists.orphans;
      conn_slot* at = list.back();
      while (at != nullptr && c.opened < at->opened)
        at = list.prev(*at); // a few steps at most: entries come in time order
      list.insert_after(at, c);
      break;
    }
    case slot_kind::time_wait:
      lists.time_wait.push_back(c);
      break;
    case slot_kind::fin_done:
      lists.fin_done.push_back(c);
      break;
    case slot_kind::waiting: {
      auto& listening = listeners_[static_cast<std::size_t>(c.listener)];
      listening.waiting.push_back(c);
      wake(listening.acceptor);
      break;
    }
    case slot_kind::none:
      break;
    }
  }
  if (silent != c.silent) { // a count's list, in the order its members reached it
    if (c.silent < silent_lists)
      lists.silent[c.silent].erase(c);
    if (silent < silent_lists)
      lists.silent[silent].push_back(c);
    c.silent = silent;
  }
}

void stack::unlist(conn_slot& c) noexcept {
  if (lists_ == nullptr)
    return;
  const bool in_use = c.in_use;
  c.in_use = false; // classified as in no list, not draining
  classify(c);
  c.in_use = in_use;
}

stack::conn_slot* stack::stuck_orphan(time::instant now) const noexcept {
  // Closed by the application (no handle, not connecting), in a closing state with data or a FIN
  // outstanding (FIN-WAIT-1, CLOSING, LAST-ACK), and either its peer has gone silent (peer_silent),
  // or it has been closed longer than the application's drain limit
  // (stack_config::tcp_orphan_drain_limit, decision 0065): the application has authorized the ABORT
  // once the limit has passed and the slot is needed, however the peer is behaving (a slow reader
  // that acknowledges a few bytes at a time, M4RR-1). The one that has timed out most often goes
  // first, the first to reach that count on a tie; with none timed out, the longest closed if its
  // limit has passed, else the first whose probes went unanswered.
  const slot_lists<conn_slot>& lists = *lists_;
  for (unsigned t = silent_lists; t-- > 1;)
    if (conn_slot* c = lists.silent[t].front())
      return c;
  conn_slot* oldest = lists.orphans.front(); // `opened`: when the application closed it
  if (oldest != nullptr && oldest->opened + cfg_.tcp_orphan_drain_limit <= now)
    return oldest;
  return lists.silent[0].front();
}

void stack::mark_blocked(conn_slot& c) noexcept {
  if (c.output == output_list::blocked)
    return;
  leave_output_list(c); // the retry sends what waited for the turn's end too
  c.output = output_list::blocked;
  lists_->blocked.push_back(c);
}

void stack::leave_output_list(conn_slot& c) noexcept {
  if (c.output == output_list::none)
    return;
  (c.output == output_list::turn ? lists_->turn : lists_->blocked).erase(c);
  c.output = output_list::none;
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

bool stack::tcp_taken(stack& s, std::uint16_t port, const void* to) noexcept {
  return !s.conn_index_.empty() && // a stack without TCP has no connection on it
         s.find_conn({s.cfg_.ip.address, port}, *static_cast<const io::ipv4_endpoint*>(to), true);
}

std::uint16_t stack::ephemeral_port(io::ipv4_endpoint to, port_check taken,
                                    const void* ctx) noexcept {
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
    // A TCP open needs a four-tuple no connection holds; the index answers that in one
    // lookup, and the same port may serve opens to other destinations (as algorithm 3
    // intends).
    // A port a UDP socket or a listener is bound to is not offered either (a listening port
    // is a service's, RFC 6056 2.2): the port index answers in a probe or two.
    const bool used = (taken != nullptr && taken(*this, p, ctx)) || ports_.bound(p);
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
      mark_blocked(c); // anything it has waits for the retry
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
    const handover went = send_ipv4(std::move(f), c.remote.address(), o->segment_size);
    if (holds_output(went)) {
      ++stats_.tcp_segments_refused;
      c.c.not_sent(*o, went == handover::broken);
      block_output(c, now);
      break;
    }
  }
  schedule(c);
  next_deadline_ = std::min({next_deadline_, c.timer_at, tx_retry_at_});
}

void stack::block_output(conn_slot& c, time::instant now) noexcept {
  ++stats_.tcp_output_blocked;
  mark_blocked(c);
  if (tx_retry_at_ == time::instant::max())
    tx_retry_at_ = now + tx_retry_backoff_;
  note_deadline(tx_retry_at_);
}

// A retry that is blocked again waits twice as long next time (up to
// tx_retry_max_delay); one that flushes everything resets the delay. The blocked
// connections are in a list, so a retry does not walk the table; those blocked again go
// to its back, after the ones this retry takes. What was written for the turn's end, or with
// io::more, goes along.
void stack::retry_blocked_output() noexcept {
  tx_retry_at_ = time::instant::max();
  tx_retry_backoff_ = std::min(tx_retry_backoff_ * 2, detail::tx_retry_max_delay);
  auto& blocked = lists_->blocked;
  for (std::size_t n = blocked.size(); n > 0 && !blocked.empty(); --n) {
    conn_slot& c = *blocked.front();
    leave_output_list(c);
    c.c.release();
    flush_conn(c);
    after_change(c);
  }
  if (tx_retry_at_ == time::instant::max())
    tx_retry_backoff_ = detail::tx_retry_delay;
}

// Sends the short writes that wait in `turn`. It takes as many connections as the list had
// when it began: a frame to our own address, or a writer that gets its room here, can bring
// in more, which are the next turn's. Nothing is resumed here, so no handler runs in it.
void stack::end_turn() noexcept {
  auto& turn = lists_->turn;
  for (std::size_t n = turn.size(); n > 0 && !turn.empty(); --n) {
    conn_slot& c = *turn.front();
    leave_output_list(c);
    c.c.release();
    if (c.c.data_due()) // else a flush, an end or an acknowledgment's output took it along
      flush_conn(c);
    after_change(c);
  }
}

void stack::after_change(conn_slot& c) noexcept {
  while (const auto t = c.c.take_released()) // acknowledged (or abandoned) lent leases
    c.lent[*t].reset();
  const auto& connection = c.c;
  const bool dead = connection.finished();
  if (c.reader) {
    // TCP readers are registered only by tcp_stream's read_awaiter and wait_awaiter (also for
    // IPv6), and only the latter's waits for more than a byte.
    auto& reader = static_cast<detail::read_wait_node&>(*c.reader);
    if (connection.sunk() > 0 || connection.readable_bytes() > reader.beyond || connection.eof() ||
        connection.error() || dead ||
        (reader.beyond != 0 &&
         static_cast<detail::look_wait_node&>(reader).too_many(connection, reader.beyond))) {
      reader.received = c.c.take_sunk(); // withdraw before a detached slot can be released
      wake(c.reader);
    }
  }
  if (c.writer) {
    if (connection.error() || !connection.can_write()) {
      wake(c.writer);
    } else if (c.writer_owned ? connection.owned_room(c.write_op->l_.size())
                              : connection.writable_bytes() > 0) {
      auto* op = c.write_op;
      op->written_ = write_now(c, op->l_, op->owned_, op->opt_, op->gather_);
      op->done_ = true;
      wake(c.writer);
    }
  }
  if (c.c.return_send_ring()) // after the waiting writer, which would only take it again
    c.tx_buffer.reset();
  if (c.connector && (connection.established_once() || dead))
    wake(c.connector);
  // A connection that ends before accept() takes it gives its slot and buffers back here.
  if (dead && !c.attached && !c.connecting)
    release_conn(c);
  else if (!c.attached || c.kind != slot_kind::none || c.draining ||
           connection.current() >= tcp::state::fin_wait_1)
    classify(c); // else an open connection with a handle, in no list: classify's first test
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
  unlist(c);
  leave_output_list(c);
  for (auto& l : c.lent)
    l.reset();
  c.c.drop_unread();   // of a connection that ended before its reader came
  c.tx_buffer.reset(); // after_change had it back with the last byte, or as the connection ended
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
  // SipHash-1-3: keyed against chains an outsider aims, at about half SipHash-2-4's cost on
  // every segment's lookup; nothing secret depends on it.
  return static_cast<std::uint32_t>(random::siphash13_words(index_key_, w));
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
  conn_slot* slot = conn(id);
  if (!slot)
    return;
  tcp::connection& connection = slot->c;
  // Detaching the handle ends application operations, independently of the FIN's
  // protocol drain. Preserve a direct delivery before abort can clear the TCP state.
  if (slot->reader) {
    auto& reader = static_cast<detail::read_wait_node&>(*slot->reader);
    reader.received = connection.take_sunk();
    if (reader.received == 0) {
      reader.closed = true;
    }
    wake(slot->reader);
  }
  if (slot->writer) {
    slot->write_op->closed_ = true;
    wake(slot->writer);
  }
  slot->attached = false;
  // The application's ABORT (RFC 9293 3.10.5), or a close with unread data (3.10.4, RFC
  // 2525 2.17): a reset. A reset drops what is unsent, so what a close finds waiting for the
  // turn's end, for more or for Nagle's algorithm goes first, as far as the windows and the
  // card take it: it can say why the connection ends (a 503, an alert).
  const bool unread = connection.unread();
  if (unread && !abortive && connection.sent_mark() != connection.written_mark()) {
    connection.push();
    flush_conn(*slot);
  }
  if ((abortive || unread) && !connection.finished())
    connection.abort();
  else {
    connection.shutdown_write();
    connection.orphan(clock_.now()); // a peer that never sends its FIN cannot hold the slot
    slot->opened = clock_.now();     // from now on: when it was closed (the drain limit's start)
  }
  flush_conn(*slot);
  // What is lent and not acknowledged goes on from the stack's own memory: the caller's pools
  // may end with the stream.
  connection.move_external([slot](std::uint16_t token, std::span<const std::byte> unsent) {
    return (slot->lent[token] = copy_in_pages(unsent)).storage();
  });
  after_change(*slot);
}

std::size_t stack::connections_in_use() const noexcept { return conns_.taken(); }

const tcp::connection* stack::connection_for(const tcp_stream& s) const noexcept {
  return const_cast<stack*>(this)->conn(s.id_) ? &const_cast<stack*>(this)->conn(s.id_)->c
                                               : nullptr;
}

} // namespace vtr::net
