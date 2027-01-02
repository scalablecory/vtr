// The QUIC connection: sent-packet records (the list each packet number space keeps of what is
// in flight, decision 0063), ACK-only packets' send times for RTT samples (RFC 9002 5.1), and
// the frames of a lost packet queued again.
#include <vtr/quic/connection.hpp>
#include <vtr/quic/larger_datagrams.hpp>

namespace vtr::quic {

namespace {
constexpr std::size_t lvl(level which) noexcept { return static_cast<std::size_t>(which); }
} // namespace

void connection::record(level l, detail::sent_packet& rec, instant now) noexcept {
  auto& s = spaces_[lvl(l)];
  rec.older = s.newest;
  rec.after_acked = std::exchange(s.newest_acked, false);
  (s.newest != nullptr ? s.newest->newer : s.oldest) = &rec;
  s.newest = &rec;
  if (rec.in_flight)
    cc_.on_sent(rec.size);
  if (rec.ack_eliciting) {
    ++s.ack_eliciting_in_flight;
    s.last_ack_eliciting = now;
  }
}

void connection::forget(space& s, detail::sent_packet& rec) noexcept {
  (rec.older != nullptr ? rec.older->newer : s.oldest) = rec.newer;
  (rec.newer != nullptr ? rec.newer->older : s.newest) = rec.older;
  if (rec.ack_eliciting && s.ack_eliciting_in_flight != 0)
    --s.ack_eliciting_in_flight;
  detail::give_record(&rec);
}

void connection::forget_sent(space& s) noexcept {
  while (s.oldest != nullptr)
    forget(s, *s.oldest);
  forget_ack_only(s);
}

void connection::drop_records() noexcept {
  for (auto& s : spaces_)
    forget_sent(s);
  while (detail::stream_slot* const s = streams_.any())
    drop_stream(*s);
  for (auto& of_kind : passed_)
    while (detail::passed_stream* const s = of_kind.any()) {
      of_kind.erase(*s);
      detail::give_record(s);
    }
}

void connection::discard(level which) noexcept {
  auto& s = spaces_[lvl(which)];
  if (s.discarded)
    return;
  s.discarded = true;
  for (const auto* rec = s.oldest; rec != nullptr; rec = rec->newer)
    if (rec->in_flight)
      cc_.on_discarded(rec->size);
  forget_sent(s);
  s.loss_time = instant::max();
  s.ack_pending = false;
  s.ack_deadline = instant::max();
  s.probe = false;
  s.read->clear();
  s.write->clear();
  pto_count_ = 0;
  set_loss_timer(now_);
}

void connection::forget_ack_only(space& s) noexcept {
  if (s.ack_only != nullptr)
    detail::give_record(std::exchange(s.ack_only, nullptr));
}

void connection::note_ack_only(space& s, std::uint64_t pn, instant time) noexcept {
  if (s.ack_eliciting_in_flight == 0)
    return; // a later sample's largest is past an eliciting packet still to come
  if (s.ack_only == nullptr)
    s.ack_only = detail::take_record<detail::ack_only_times>();
  detail::ack_only_times& kept = *s.ack_only;
  if (kept.count == kept.most) { // the oldest goes
    kept.first = (kept.first + 1) % kept.most;
    --kept.count;
  }
  kept.sent[(kept.first + kept.count) % kept.most] = {pn, time};
  ++kept.count;
}

bool connection::take_ack_only(space& s, std::uint64_t pn, instant& out_time) noexcept {
  if (s.ack_only == nullptr)
    return false;
  detail::ack_only_times& kept = *s.ack_only;
  while (kept.count > 0) {
    const auto& front = kept.sent[kept.first];
    if (front.pn > pn)
      return false;
    kept.first = (kept.first + 1) % kept.most;
    --kept.count;
    if (front.pn == pn) {
      out_time = front.time;
      return true;
    }
  }
  return false;
}

// What stream `s` has to send again of frame `f`, which was lost.
bool connection::requeue_of(detail::stream_slot& s, const detail::sent_frame& f,
                            bool firsts) noexcept {
  using detail::frame_kind;
  using detail::recv_state;
  using detail::send_state;
  switch (f.kind) {
  case frame_kind::stream:
    if (s.tx_state == send_state::reset_sent || s.tx_state == send_state::reset_recvd)
      return false;
    if (firsts)
      s.tx.first_again(cfg_.max_datagram_size);
    else if (f.len)
      s.tx.on_lost(f.offset, f.offset + f.len);
    s.fin_pending |= f.fin && !s.fin_acked;
    return true;
  case frame_kind::reset_stream:
    return s.reset_pending |= s.tx_state == send_state::reset_sent;
  case frame_kind::stop_sending:
    return s.stop_pending |= s.rx_state == recv_state::recv || s.rx_state == recv_state::size_known;
  case frame_kind::max_stream_data:
    return s.max_data_pending |= s.rx_state == recv_state::recv;
  default: // stream_data_blocked
    return s.blocked_pending |= s.tx.next >= s.tx_limit && f.offset == s.tx_limit;
  }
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
    case frame_kind::reset_stream:
    case frame_kind::stop_sending:
    case frame_kind::max_stream_data:
    case frame_kind::stream_data_blocked:
      if (auto* s = streams_.find(f.id); s != nullptr && requeue_of(*s, f, firsts)) {
        touch(*s);
        // The packet after a second PTO takes nothing but first bytes, so these come first.
        if (firsts && static_cast<detail::owed_hook*>(s)->linked()) {
          owed_.erase(*s);
          owed_.push_front(*s);
        }
      }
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
