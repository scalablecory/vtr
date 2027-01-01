// The QUIC connection: sent-packet records (the ring each packet number space keeps of
// what is in flight, decision 0063), ACK-only packets' send times for RTT samples (RFC
// 9002 5.1), and the frames of a lost packet queued again.
#include <vtr/quic/connection.hpp>
#include <vtr/quic/larger_datagrams.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t lvl(level which) noexcept { return static_cast<std::size_t>(which); }
} // namespace

void connection::compact(space& s) noexcept {
  const std::size_t size = s.ring.size();
  while (s.count > 0 && !s.ring[s.head].live) {
    s.head = (s.head + 1) % size;
    --s.count;
  }
  if (s.count < size)
    return;
  // Full with holes: close them up, keeping the order.
  std::size_t out = 0;
  for (std::size_t i = 0; i < s.count; ++i) {
    auto& r = s.ring[(s.head + i) % size];
    if (!r.live)
      continue;
    if (i != out)
      s.ring[(s.head + out) % size] = r;
    ++out;
  }
  for (std::size_t i = out; i < s.count; ++i)
    s.ring[(s.head + i) % size].live = false;
  s.count = out;
}

detail::sent_packet* connection::slot_for_record(level l, instant) noexcept {
  auto& s = spaces_[lvl(l)];
  const std::size_t size = s.ring.size();
  if (s.count == size)
    compact(s);
  if (s.count == size) {
    // Every record is live: the oldest is sent again now (decision 0063), so the ring
    // never blocks a probe. New data does not get here: it waits while the ring is full.
    auto& old = s.ring[s.head];
    ++stats_.evicted_records;
    requeue(l, old);
    if (mem_.larger != nullptr && mem_.larger->is_probe(old))
      (void)mem_.larger->calls_.lost(*this, old);
    if (new_reno* const window = window_of(old); window != nullptr && old.in_flight)
      window->on_discarded(old.size);
    if (old.ack_eliciting && s.ack_eliciting_in_flight)
      --s.ack_eliciting_in_flight;
    old.live = false;
    compact(s);
  }
  auto* slot = &s.ring[(s.head + s.count) % size];
  ++s.count;
  return slot;
}

void connection::record(level l, const detail::sent_packet& rec, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  auto* slot = slot_for_record(l, now);
  *slot = rec;
  slot->live = true;
  if (rec.in_flight)
    cc_.on_sent(rec.size);
  if (rec.ack_eliciting) {
    ++s.ack_eliciting_in_flight;
    s.last_ack_eliciting = now;
  }
}

void connection::discard(level which) noexcept {
  auto& s = spaces_[lvl(which)];
  if (s.discarded)
    return;
  s.discarded = true;
  for (std::size_t i = 0; i < s.count; ++i) {
    auto& rec = s.ring[(s.head + i) % s.ring.size()];
    if (rec.live && rec.in_flight)
      cc_.on_discarded(rec.size);
    rec.live = false;
  }
  s.head = s.count = 0;
  s.ack_eliciting_in_flight = 0;
  s.loss_time = instant::max();
  s.ack_pending = false;
  s.ack_deadline = instant::max();
  s.probe = false;
  s.read->clear();
  s.write->clear();
  pto_count_ = 0;
  set_loss_timer(now_);
}

void connection::note_ack_only(space& s, std::uint64_t pn, instant time) noexcept {
  const std::size_t size = s.ack_only.size();
  if (s.ack_eliciting_in_flight == 0) {
    s.ack_only_count = 0; // a later sample's largest is past an eliciting packet still to come
    return;
  }
  if (size == 0)
    return;
  if (s.ack_only_count == size) { // the oldest goes
    s.ack_only_head = (s.ack_only_head + 1) % size;
    --s.ack_only_count;
  }
  s.ack_only[(s.ack_only_head + s.ack_only_count) % size] = {pn, time};
  ++s.ack_only_count;
}

bool connection::take_ack_only(space& s, std::uint64_t pn, instant& out_time) noexcept {
  const std::size_t size = s.ack_only.size();
  while (s.ack_only_count > 0) {
    const auto& front = s.ack_only[s.ack_only_head];
    if (front.pn > pn)
      return false;
    s.ack_only_head = (s.ack_only_head + 1) % size;
    --s.ack_only_count;
    if (front.pn == pn) {
      out_time = front.time;
      return true;
    }
  }
  return false;
}

void connection::requeue(level l, const detail::sent_packet& p, bool firsts) noexcept {
  using detail::frame_kind;
  auto& sp = spaces_[lvl(l)];
  for (std::size_t i = 0; i < p.nframes; ++i) {
    const auto& f = p.frames[i];
    switch (f.kind) {
    case frame_kind::crypto:
      sp.ctx.on_lost(f.offset, f.offset + f.len);
      break;
    case frame_kind::stream:
      if (auto* s = find_stream(f.id); s && s->tx_state != detail::send_state::reset_sent &&
                                       s->tx_state != detail::send_state::reset_recvd) {
        if (firsts)
          s->tx.first_again(cfg_.max_datagram_size);
        else if (f.len)
          s->tx.on_lost(f.offset, f.offset + f.len);
        if (f.fin && !s->fin_acked)
          s->fin_pending = true;
      }
      break;
    case frame_kind::reset_stream:
      if (auto* s = find_stream(f.id); s && s->tx_state == detail::send_state::reset_sent)
        s->reset_pending = true;
      break;
    case frame_kind::stop_sending:
      if (auto* s = find_stream(f.id); s && (s->rx_state == detail::recv_state::recv ||
                                             s->rx_state == detail::recv_state::size_known))
        s->stop_pending = true;
      break;
    case frame_kind::max_stream_data:
      if (auto* s = find_stream(f.id); s && s->rx_state == detail::recv_state::recv)
        s->max_data_pending = true;
      break;
    case frame_kind::stream_data_blocked:
      if (auto* s = find_stream(f.id); s && s->tx.next >= s->tx_limit && f.offset == s->tx_limit)
        s->blocked_pending = true;
      break;
    case frame_kind::max_data:
      max_data_pending_ = true;
      break;
    case frame_kind::data_blocked:
      data_blocked_pending_ = tx_data_ >= tx_max_data_ && f.offset == tx_max_data_;
      break;
    case frame_kind::max_streams_bidi:
      max_streams_bidi_pending_ = true;
      break;
    case frame_kind::max_streams_uni:
      max_streams_uni_pending_ = true;
      break;
    case frame_kind::streams_blocked_bidi:
      streams_blocked_bidi_pending_ = next_local_bidi_ >= peer_max_bidi_;
      break;
    case frame_kind::streams_blocked_uni:
      streams_blocked_uni_pending_ = next_local_uni_ >= peer_max_uni_;
      break;
    case frame_kind::new_connection_id:
      for (auto& c : local_cids_)
        if (c.live && c.seq == f.id)
          c.announce = true;
      break;
    case frame_kind::retire_connection_id:
      on_retire_lost(f.id);
      break;
    case frame_kind::handshake_done:
      handshake_done_pending_ = true;
      break;
    }
  }
}

} // namespace vtr::quic
