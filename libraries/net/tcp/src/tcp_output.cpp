// tcp::connection, segment output: the advertised window, the SACK blocks we report, a
// segment's header (make), the choice of what goes next (next_output: reset, SYN,
// retransmission, keepalive, new data under Nagle, the windows and pacing, tail loss
// probe, window probe, FIN, ACK) and the undoing of a segment that never left (not_sent).
#include <vtr/tcp/tcp.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

std::uint32_t connection::receive_window() const noexcept {
  const std::int32_t left = seq{window_.edge()} - rcv_nxt_; // below 0: the FIN took a number
  return left > 0 ? static_cast<std::uint32_t>(left) : 0;
}

// The least window that we open: a full segment, or half of a window that is smaller than two.
std::int32_t connection::least_opening() const noexcept {
  return static_cast<std::int32_t>(std::min<std::uint32_t>(mss_, window_.window() / 2));
}

// The window that a segment would say if the edge moved now, in steps of the scale. Below 0 when
// more lies unread than the window aimed at, which may have shrunk (a quiet time, a slow reader).
std::int32_t connection::next_window() const noexcept {
  return (rx_.begin() + window_.window() - rcv_nxt_) >> rcv_shift_ << rcv_shift_;
}

// What was read since the last segment counts now: the edge may move with what leaves next. A
// segment of its own goes only when the window that it says, in steps of the scale, is larger
// than the last by one segment or half the window (RFC 9293 3.8.6.2.2): else the next
// acknowledgment tells it.
void connection::open_window(time::instant now) noexcept {
  was_read_ = false;
  window_.consumed(rx_.begin().v, now, largest_window());
  if (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2)
    return;
  if (opens_window())
    ack_now_ = true;
}

bool connection::opens_window() const noexcept {
  return next_window() >= static_cast<std::int32_t>(rcv_wnd_advertised_) + least_opening();
}

// Up to the edge that was told, or the one that a segment of its own will tell, which goes only
// for a large enough opening. The window is told in steps of the scale, rounded down, so the
// last step is told in part or not at all.
std::size_t connection::most_unread() const noexcept {
  const std::uint32_t told = rx_.size() + receive_window();
  const std::uint32_t opens = window_.window() - static_cast<std::uint32_t>(least_opening());
  const std::uint32_t edge = std::max(told, opens);
  const std::uint32_t step = 1u << rcv_shift_;
  return std::max(rx_.size(), edge >= step ? edge - step + 1 : 0);
}

std::uint16_t connection::window_field() const noexcept {
  return static_cast<std::uint16_t>(std::min<std::uint32_t>(receive_window() >> rcv_shift_, 65535));
}

std::uint32_t connection::payload_max() const noexcept {
#if VTR_TCP_SACK
  if (const unsigned blocks = sack_blocks(); blocks > 0)
    return mss_ > 4 + 8 * blocks + 64 ? mss_ - (4 + 8 * blocks) : 64;
#endif
  return mss_;
}

#if VTR_TCP_SACK
unsigned connection::sack_blocks() const noexcept {
  if (!sack_on_)
    return 0;
  const auto want =
      static_cast<unsigned>(rx_.ranges().size()) + (dsack_.begin != dsack_.end ? 1u : 0u);
  return std::min(want, max_sack_blocks - (timestamps_on() ? 1u : 0u));
}

void connection::fill_sack(segment& s) noexcept {
  // RFC 2018 4: the first block holds the latest out-of-order segment, the others the
  // ranges updated most recently before it; four fit, three beside timestamps. A D-SACK
  // (RFC 2883 4) goes ahead of them, followed by the range that holds it if one does
  // (4.1.2), which then is not repeated.
  const unsigned blocks = sack_blocks();
  unsigned b = 0;
  const std::span<const receive_buffer::range> ranges = rx_.ranges();
  std::size_t holder = ranges.size(); // none
  if (dsack_.begin != dsack_.end && b < blocks) {
    s.sack[b++] = {dsack_.begin, dsack_.end};
    for (std::size_t i = 0; i < ranges.size(); ++i)
      if (ranges[i].begin <= dsack_.begin && dsack_.end <= ranges[i].end)
        holder = i;
    if (holder < ranges.size() && b < blocks)
      s.sack[b++] = {ranges[holder].begin, ranges[holder].end};
  }
  dsack_ = {};
  for (std::size_t i = ranges.size(); i-- > 0 && b < blocks;)
    if (i != holder)
      s.sack[b++] = {ranges[i].begin, ranges[i].end};
  s.sack_count = static_cast<std::uint8_t>(b);
}
#endif

void connection::arm_rto(time::instant now) noexcept {
  if (rto_deadline_ == time::instant::max())
    rto_deadline_ = now + rto_;
}

outgoing connection::make(std::uint8_t flags, seq s) noexcept {
  outgoing o;
  o.seg.flags = flags;
  o.seg.sequence = s;
  if (flags & flag::ack) {
    o.seg.acknowledgment = rcv_nxt_;
    delack_deadline_ = time::instant::max();
    unacked_segments_ = 0;
  }
#if VTR_TCP_TIMESTAMPS
  // Every segment once negotiated, and our SYN when offered (RFC 7323 3.2); a SYN
  // without ACK echoes 0, every other segment TS.Recent.
  if (ts_on_ || ((flags & flag::syn) && ts_offered_)) {
    o.seg.has_ts = true;
    o.seg.tsval = ts_clock(now_);
    o.seg.tsecr = (flags & flag::ack) ? ts_recent_ : 0;
  }
  if (flags & flag::ack)
    last_ack_sent_ = rcv_nxt_;
#endif
#if VTR_TCP_SACK
  // Every ACK while out-of-order data is held (RFC 2018 4: SHOULD on every ACK that does
  // not acknowledge the highest sequence number received).
  if (sack_on_ && (flags & flag::ack) && !(flags & (flag::syn | flag::rst)))
    fill_sack(o.seg);
#endif
#if VTR_TCP_ECN
  if (ece_pending_ && (flags & flag::ack) && !(flags & (flag::syn | flag::rst)))
    o.seg.flags |= flag::ece;
#endif
  if (flags & flag::syn) { // the window in a SYN is never scaled (RFC 7323 2.2)
    o.seg.window = static_cast<std::uint16_t>(std::min<std::uint32_t>(cfg_.largest_window, 65535));
    rcv_wnd_advertised_ = o.seg.window;
  } else {
    // No silly window (RFC 9293 3.8.6.2.2): the edge waits until a full segment fits before it.
    if (next_window() >= least_opening())
      window_.offer(now_);
    o.seg.window = window_field();
    rcv_wnd_advertised_ = std::uint32_t{o.seg.window} << rcv_shift_;
  }
  ack_now_ = false;
  ++stats_.segments_out;
  return o;
}

std::optional<outgoing> connection::next_output(time::instant now, std::uint32_t burst) noexcept {
  now_ = now;
  if (was_read_)
    open_window(now);
  if (rst_now_) {
    rst_now_ = false;
    return make(flag::rst | flag::ack, bare_sequence());
  }
  if (rst_bare_) {
    rst_bare_ = false;
    const bool ack = ack_now_; // a pending ACK still goes, after the reset
    auto o = make(flag::rst, rst_seq_);
    ack_now_ = ack;
    return o;
  }
  switch (state_) {
  case state::closed:
    return std::nullopt;
  case state::syn_sent:
  case state::syn_received:
    return output_handshake(now);
  default:
    break;
  }

  if (keepalive_now_) {
    keepalive_now_ = false;
    // Data written since the timer expired goes in its place, and draws an ACK as well.
    if (idle() && state_ != state::time_wait) {
      ++keepalive_sent_;
      ++stats_.keepalive_probes;
      return make(flag::ack, snd_una_ - 1); // RFC 1122 4.2.3.6: SEG.SEQ = SND.NXT-1
    }
  }
  const bool sending_state = state_ == state::established || state_ == state::close_wait ||
                             state_ == state::fin_wait_1 || state_ == state::closing ||
                             state_ == state::last_ack;
  if (sending_state) {
    const seq end = data_end();
    if (retransmit_one_) {
      retransmit_one_ = false;
      if (auto o = output_retransmission(end, now))
        return o;
    }
    // A push is spent once SND.NXT has passed what was written before it, whatever moved
    // it there (checked on every send, so sequence wrap never revives a stale one).
    if (push_now_ && !(snd_nxt_ < push_end_))
      push_now_ = false;
#if VTR_TCP_RACK
    // A tail loss probe owed (RFC 8985 7.3): new data if the peer's window takes it, past
    // the congestion window; else the last segment again.
    bool tlp = tlp_now_;
    tlp_now_ = false;
#else
    constexpr bool tlp = false;
#endif
    if (snd_nxt_ < end) {
      if (auto o = output_new_data(end, burst, tlp, now))
        return o;
    }
#if VTR_TCP_RACK
    if (tlp) {
      if (auto o = output_tail_probe(end, now))
        return o;
    }
#endif
    if (auto o = output_window_probe(end, now))
      return o;
    if (auto o = output_fin(end, now))
      return o;
  }
  if (ack_now_)
    return make(flag::ack, bare_sequence());
  return std::nullopt;
}

// The number of a segment without data (an ACK, a reset): one that the peer accepts, or it
// discards what the segment says. As a rule the highest sequence number sent (RFC 9293's
// SND.NXT, which never moves back), not snd_nxt_: after a timeout snd_nxt_ is rewound to
// resend from SND.UNA, and a number below the peer's RCV.NXT is unacceptable. With both sides
// retransmitting, each would drop the other's ACKs until both timed out.
//
// But never past the right edge of the peer's window, which is where SND.NXT stands after a
// probe of a shut one, or after the peer took a part of its window back: until the next probe
// the peer would hear of nothing that we received. Linux stays at the edge too
// (tcp_acceptable_seq). A peer that took the probe's byte answers it at once, and until then
// may find one ACK too old. An edge that lies less than a step of the peer's window scale
// before SND.NXT is rounding, and no window taken back (RFC 7323 2.4).
//
// This rests on receive_window(), whose right edge never moves left. If ours did too, while the
// peer's has, each side could find the other's ACKs too old and answer them for ever.
seq connection::bare_sequence() const noexcept {
  const seq edge = snd_una_ + snd_wnd_;
  if (snd_max_ <= edge || snd_una_ < data_seq_) [[likely]] // our SYN is no probe
    return snd_max_;
  const auto past = static_cast<std::uint32_t>(snd_max_ - edge);
  const bool probe = snd_wnd_ == 0 && past == 1;
  return !probe && past < (1u << snd_shift_) ? snd_max_ : edge;
}

// SYN-SENT and SYN-RECEIVED (next_output): our SYN or SYN-ACK, first or again, else the
// ACK owed in SYN-RECEIVED; nothing else goes before the handshake completes.
std::optional<outgoing> connection::output_handshake(time::instant now) noexcept {
  if (snd_nxt_ == iss_) {
    if (snd_max_ != iss_)
      ++stats_.retransmissions;
    auto o = make(state_ == state::syn_sent ? flag::syn
                                            : static_cast<std::uint8_t>(flag::syn | flag::ack),
                  iss_);
    o.seg.mss = cfg_.mss;
    if (ws_offered_)
      o.seg.wscale = static_cast<std::int8_t>(window_shift_for(cfg_.largest_window));
#if VTR_TCP_SACK
    o.seg.sack_permitted = sack_offered_;
#endif
#if VTR_TCP_ECN
    // An ECN-setup SYN (ECE and CWR), unless one already timed out: a path that drops
    // such SYNs gets a plain one (RFC 3168 6.1.1.1). An ECN-setup SYN-ACK: ECE alone.
    if (state_ == state::syn_sent) {
      if (retries_ > 0)
        ecn_offered_ = false;
      if (ecn_offered_)
        o.seg.flags |= flag::ece | flag::cwr;
    } else if (ecn_on_) {
      o.seg.flags |= flag::ece;
    }
#endif
    snd_nxt_ = iss_ + 1;
    if (snd_max_ < snd_nxt_)
      snd_max_ = snd_nxt_;
    if (!rtt_active_ && retries_ == 0) {
      rtt_active_ = true;
      rtt_seq_ = iss_;
      rtt_start_ = now;
    }
    arm_rto(now);
    return o;
  }
  if (ack_now_ && state_ == state::syn_received)
    return make(flag::ack, snd_nxt_);
  ack_now_ = false;
  return std::nullopt;
}

// The retransmission owed (retransmit_one_, cleared by next_output): in SACK recovery the
// next lost hole, else the segment at SND.UNA, else a FIN sent and unacknowledged. Nothing
// if none is due (the caller goes on to new data). It ends at SND.MAX: bytes that wait behind
// it unsent would draw an acknowledgment that process_ack refuses as one of data never sent.
std::optional<outgoing>
connection::output_retransmission(seq end, [[maybe_unused]] time::instant now) noexcept {
  const seq sent_end = snd_max_ < end ? snd_max_ : end;
#if VTR_TCP_SACK
  if (sack_on_ && in_recovery_ && snd_una_ < sent_end) {
    // The next lost hole (RFC 6675 NextSeg rule 1); without one, SND.UNA if this
    // recovery has not resent it yet (NewReno's rule, for the first loss and after a
    // partial ACK); otherwise nothing: the segment goes as new data, if any.
    auto [at, n] = next_hole(rxt_next_, now);
    if (n == 0 && !(snd_una_ < rxt_next_)) {
      at = snd_una_;
      n = std::min(static_cast<std::uint32_t>(sent_end - snd_una_), payload_max());
    }
    if (n > 0) {
      auto o = make(flag::ack | flag::psh, at);
      o.payload_offset = static_cast<std::size_t>(at - data_seq_);
      o.payload_length = n;
#if VTR_TCP_RACK
      if (rack_on()) {
        if (at < rxt_next_) // below the mark: resent already in this recovery
          ++stats_.rack_lost_retransmissions;
        xmit_note(at, at + n, now, true);
      }
#endif
      // A hole below the mark (RACK: its retransmission was lost) leaves the mark.
      if (rxt_next_ < at + n)
        rxt_next_ = at + n;
      ++stats_.retransmissions;
      if (at != snd_una_)
        ++stats_.sack_retransmissions;
      return o;
    }
  } else
#endif
      if (snd_una_ < sent_end) {
    const auto n =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(sent_end - snd_una_), payload_max());
    auto o = make(flag::ack | flag::psh, snd_una_);
    o.payload_offset = static_cast<std::size_t>(snd_una_ - data_seq_);
    o.payload_length = n;
    ++stats_.retransmissions;
    return o;
  }
  if (fin_sent_ && snd_una_ == end) {
    ++stats_.retransmissions;
    return make(flag::fin | flag::ack, end);
  }
  return std::nullopt;
}

// New data from SND.NXT (below `end`, next_output), within the windows, Nagle and pacing:
// up to `burst` bytes as one output, cut by the device into full-sized segments. A tail
// loss probe (`probe`) may go past the congestion window. Nothing if all of it is held.
std::optional<outgoing> connection::output_new_data(seq end, std::uint32_t burst, bool probe,
                                                    time::instant now) noexcept {
  // Restart after idle (RFC 5681 4.1): no new data for longer than an RTO.
  if (flight() == 0 && last_send_ != time::instant::max() && now - last_send_ > rto_)
    cc_.on_idle(cfg_.initial_window * mss_);
  // Limited transmit (RFC 3042, RFC 5681 3.2): the first two duplicate ACKs each let
  // one new segment out beyond cwnd, without changing it.
  std::uint32_t limited =
      !in_recovery_ && dup_acks_ < 3 && snd_nxt_ == snd_max_ ? dup_acks_ * mss_ : 0;
#if VTR_TCP_RACK
  // While RACK waits for a hole that may only be late, more than two may come: then every
  // SACKed byte, which has left the network, lets a new one in (RFC 4653's extended limited
  // transmit). Without it nothing would be in flight when the wait ends, and one more loss
  // would take a timeout to repair.
  if (!in_recovery_ && snd_nxt_ == snd_max_ && rack_only(snd_una_))
    limited = std::max(limited, sacked_above(snd_una_));
#endif
  const std::uint32_t in_flight = static_cast<std::uint32_t>(snd_nxt_ - snd_una_);
  const std::uint32_t usable =
      std::min(snd_wnd_, std::max(cc_.window() + limited, probe ? in_flight + mss_ : 0u));
  const std::uint32_t can = usable > in_flight ? usable - in_flight : 0;
  const auto avail = static_cast<std::uint32_t>(end - snd_nxt_);
  const std::uint32_t full = payload_max();
  // With a burst, several full-sized segments go as one output (the device cuts it,
  // copying the header and its options to each); never one carrying URG or CWR, whose
  // flags belong on one segment only, nor a D-SACK, which reports a duplicate once
  // (RFC 2883 4): that output is one segment and the burst follows it.
  std::uint32_t most = full;
  bool one = snd_urgent_ && snd_up_ > snd_nxt_;
#if VTR_TCP_ECN
  one = one || (ecn_on_ && cwr_pending_);
#endif
#if VTR_TCP_SACK
  one = one || dsack_.begin != dsack_.end;
#endif
  if (burst > full && !one)
    most = burst;
  std::uint32_t n = std::min({avail, can, most});
  // Cut short by the burst or a window: whole segments now, the rest as a single
  // segment would go.
  if (n > full && n < avail)
    n = n / full * full;
  // What is left after the last full segment stays for a promise of more (held()): asked
  // before the rules for small segments, so that no persist timer runs for it. Neither a
  // retransmission nor a tail loss probe asks.
  if (promised_ != 0 && snd_nxt_ >= snd_max_ && !probe) {
    const std::uint32_t tail = avail < full ? avail : n == avail ? n % full : 0;
    if (tail != 0 && stays(tail, full))
      n = std::min(n, avail - tail);
  }
  // Nagle and sender SWS avoidance (RFC 1122 4.2.3.4, RFC 9293 3.8.6.2.1): send a
  // full-sized segment; or, when nothing is outstanding (or Nagle is off, or the
  // application is closing), all remaining data or at least half the largest window
  // the peer has offered. Retransmissions (snd_nxt < snd_max) are never held.
  if (n > 0 && n < full && snd_nxt_ >= snd_max_ && nagle_holds(n, avail, can, full, now))
    n = 0;
  // Pacing: what goes from here (new data, and go-back-N after a timeout) waits for its
  // time; the fast and RACK retransmissions above do not. Before an RTT sample SRTT is
  // 0 and nothing is held; a tail loss probe comes at least 2 SRTT after the last send,
  // past any pacing time. The timer clears the deadline (on_timer) before the send.
#if VTR_TCP_PACING
  if (n > 0 && cfg_.pacing && now < pace_next_) {
    if (pace_deadline_ != pace_next_)
      ++stats_.pacing_holds;
    pace_deadline_ = pace_next_;
    n = 0;
  }
#endif
  if (n == 0)
    return std::nullopt;
  const bool retransmission = snd_nxt_ < snd_max_;
#if VTR_TCP_PACING
  if (cfg_.pacing) {
    // The next new data goes when this has left at pct% of cwnd / SRTT (bytes over a
    // rate never above the window; the SRTT at most a minute: no overflow).
    const std::uint64_t pct =
        cc_.window() < cc_.ssthresh() ? cfg_.pacing_ss_percent : cfg_.pacing_ca_percent;
    const std::uint64_t srtt = static_cast<std::uint64_t>(std::min(srtt_, time::seconds(60)).ns);
    const std::uint64_t per = std::max<std::uint64_t>(cc_.window() * pct, 1);
    pace_next_ =
        std::max(pace_next_, now) + time::duration{static_cast<std::int64_t>(n * srtt * 100 / per)};
  }
#endif
  // A queued FIN rides with the last byte when the peer's window has room for it too
  // (it takes one sequence number); otherwise it follows on its own. The congestion
  // window does not hold it back: a FIN on its own is not held either.
  const bool fin = fin_queued_ && n == avail && in_flight + n < snd_wnd_;
  auto o = make(
      static_cast<std::uint8_t>(flag::ack | (n == avail ? flag::psh : 0) | (fin ? flag::fin : 0)),
      snd_nxt_);
  o.payload_offset = static_cast<std::size_t>(snd_nxt_ - data_seq_);
  o.payload_length = n;
  o.segment_size = n > full ? full : 0;
  if (snd_urgent_ && snd_up_ > snd_nxt_) {
    o.seg.flags |= flag::urg;
    o.seg.urgent = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(static_cast<std::uint32_t>(snd_up_ - snd_nxt_), 65535));
  }
#if VTR_TCP_ECN
  // New data is ECN-capable, ECT(0); retransmissions, pure ACKs, window probes and
  // SYNs never are (RFC 3168 6.1.1, 6.1.4 to 6.1.6). The first new data after a
  // window cut carries CWR (6.1.2).
  if (ecn_on_ && !retransmission) {
    o.seg.ecn = ecn::ect0;
    if (cwr_pending_) {
      o.seg.flags |= flag::cwr;
      cwr_pending_ = false;
    }
  }
#endif
  if (retransmission)
    ++stats_.retransmissions;
  else if (!rtt_active_) {
    rtt_active_ = true;
    rtt_seq_ = snd_nxt_;
    rtt_start_ = now;
  }
  snd_nxt_ += n;
  if (fin) {
    fin_sent_ = true;
    snd_nxt_ = end + 1;
  }
  if (snd_max_ < snd_nxt_)
    snd_max_ = snd_nxt_;
  last_send_ = now;
  arm_rto(now);
#if VTR_TCP_RACK
  if (rack_on()) {
    xmit_note(o.seg.sequence, o.seg.sequence + n, now, retransmission);
    if (probe) {
      tlp_out_ = true;
      tlp_retx_ = false;
      tlp_end_ = snd_nxt_;
      ++stats_.tlp_probes;
    }
    tlp_arm(now);
  }
#endif
  return o;
}

// Whether Nagle or sender SWS avoidance holds `n` new bytes (less than `full`, of `avail`
// written, `can` fitting the windows) back (output_new_data). Held by the peer's small
// window alone, with nothing outstanding, it arms the SWS override on the persist timer.
bool connection::nagle_holds(std::uint32_t n, std::uint32_t avail, std::uint32_t can,
                             std::uint32_t full, time::instant now) noexcept {
  const bool idle = snd_nxt_ == snd_una_;
  const bool push = cfg_.nodelay || fin_queued_ || push_now_ || idle;
  const bool enough = n == avail || (max_snd_wnd_ > 0 && n >= max_snd_wnd_ / 2);
  if (push && enough)
    return false;
  ++stats_.nagle_holds;
  if (idle && can < std::min<std::uint32_t>(avail, full)) {
    // Held only by the peer's small window with nothing outstanding: the SWS
    // override timeout (RFC 9293 3.8.6.2.1), run on the persist timer, sends what
    // fits when it expires.
    if (probe_now_) {
      probe_now_ = false;
      return false;
    }
    if (persist_deadline_ == time::instant::max())
      persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
  }
  return true;
}

#if VTR_TCP_RACK
// A tail loss probe that no new data could carry (next_output): the last segment sent
// goes again. Nothing if none is outstanding or the peer's window is closed.
std::optional<outgoing> connection::output_tail_probe(seq end, time::instant now) noexcept {
  const seq sent_end = snd_max_ < end ? snd_max_ : end;
  if (snd_una_ < sent_end && snd_wnd_ > 0) {
    const std::uint32_t outstanding = static_cast<std::uint32_t>(sent_end - snd_una_);
    const std::uint32_t n = std::min(outstanding, payload_max());
    const seq at = sent_end - n;
    auto o = make(flag::ack | flag::psh, at);
    o.payload_offset = static_cast<std::size_t>(at - data_seq_);
    o.payload_length = n;
    xmit_note(at, sent_end, now, true);
    tlp_out_ = tlp_retx_ = true;
    tlp_end_ = sent_end;
    ++stats_.tlp_probes;
    ++stats_.retransmissions;
    return o;
  }
  return std::nullopt;
}
#endif

// Zero-window probe (RFC 9293 3.8.6.1): with the peer's window closed, each expiry of
// the persist timer sends the first unacknowledged byte. The byte is ordinary sequence
// space: SND.NXT moves past it, so a peer that accepts it can acknowledge it (with the
// window open or still closed). A refused or lost probe is sent again from SND.UNA at
// the next expiry. The persist timer, not the RTO, owns a closed window, so probes the
// peer answers never time the connection out. Nothing asks for what is held() alone: it
// would not go with an open window either.
std::optional<outgoing> connection::output_window_probe(seq end, time::instant now) noexcept {
  if (snd_wnd_ == 0 && snd_una_ < end && snd_nxt_ - snd_una_ <= 1 && !idle()) {
    if (probe_now_) {
      probe_now_ = false;
      ++probes_unanswered_;
      ++stats_.window_probes;
      auto o = make(flag::ack, snd_una_);
      o.payload_offset = static_cast<std::size_t>(snd_una_ - data_seq_);
      o.payload_length = 1;
      snd_nxt_ = snd_una_ + 1;
      if (snd_max_ < snd_nxt_)
        snd_max_ = snd_nxt_;
      last_send_ = now;
      return o;
    }
    if (persist_deadline_ == time::instant::max())
      persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
  }
  return std::nullopt;
}

// A queued FIN once all data has gone (next_output), or nothing while it waits for room.
std::optional<outgoing> connection::output_fin(seq end, time::instant now) noexcept {
  if (fin_queued_ && snd_nxt_ == end) {
    // The FIN takes one sequence number. With no room for it in the peer's window it
    // would be outside the window (RFC 9293 3.10.7.4: unacceptable), and the RTO would
    // count the peer's refusals as losses: it waits for the persist timer instead and
    // goes as the window probe, which R2 bounds (probes_unanswered_).
    const bool room = static_cast<std::uint32_t>(end - snd_una_) < snd_wnd_;
    if (!room && !probe_now_) {
      if (persist_deadline_ == time::instant::max())
        persist_deadline_ = now + std::max(rto_, cfg_.persist_min);
    } else {
      if (!room) {
        probe_now_ = false;
        ++probes_unanswered_;
        ++stats_.window_probes;
      } else if (fin_sent_) {
        ++stats_.retransmissions;
      }
      fin_sent_ = true;
      auto o = make(flag::fin | flag::ack, end);
      snd_nxt_ = end + 1;
      if (snd_max_ < snd_nxt_)
        snd_max_ = snd_nxt_;
      if (room)
        arm_rto(now);
      last_send_ = now;
      return o;
    }
  }
  return std::nullopt;
}

void connection::not_sent(const outgoing& o, bool probes_count) noexcept {
  ++stats_.not_sent;
  const std::uint8_t f = o.seg.flags;
  ack_now_ = true; // whatever it acknowledged is still owed (make() cleared the obligation)
  if (f & flag::rst) {
    if (f & flag::ack)
      rst_now_ = true;
    else
      rst_bare_ = true; // rst_seq_ is unchanged
    return;
  }
  // Sequence space the segment consumed: SYN and FIN count one each (RFC 9293 3.4).
  const std::uint32_t len = static_cast<std::uint32_t>(o.payload_length) +
                            ((f & flag::syn) ? 1u : 0u) + ((f & flag::fin) ? 1u : 0u);
#if VTR_TCP_RACK
  // (Its transmission stays logged: it goes again, and that replaces the record.)
  if (tlp_out_ && o.payload_length > 0 &&
      tlp_end_ == o.seg.sequence + static_cast<std::uint32_t>(o.payload_length)) {
    tlp_out_ = false; // the probe never left: it is owed again
    tlp_now_ = true;
  }
#endif
  if (len == 0) {
    if (!probes_count && o.seg.sequence == snd_una_ - 1 && o.seg.sequence != snd_nxt_) {
      keepalive_now_ = true; // RFC 1122 4.2.3.6 probe: it goes again, and counts then
      --keepalive_sent_;
      --stats_.keepalive_probes;
    }
    return; // a pure ACK: ack_now_ resends it
  }
  if (o.seg.sequence + len == snd_nxt_) {
    // The latest segment: SND.NXT goes back to its start. SND.MAX stays, so the resend
    // counts as a retransmission and the ACK checks still accept what was sent before.
    snd_nxt_ = o.seg.sequence;
    if (rtt_active_ && rtt_seq_ == o.seg.sequence)
      rtt_active_ = false; // it was never timed on the wire
    if (!probes_count && snd_wnd_ == 0 &&
        (o.payload_length == 1 || (o.payload_length == 0 && (f & flag::fin)))) {
      probe_now_ = true; // a zero-window probe (a byte, or the FIN) goes again, and counts then
      if (probes_unanswered_ > 0) // 0: a byte that was sent again, and no probe
        --probes_unanswered_;
    }
  } else if (o.seg.sequence == snd_una_) {
    retransmit_one_ = true; // a retransmission from SND.UNA that did not move SND.NXT
#if VTR_TCP_SACK
    if (in_recovery_ && rxt_next_ == o.seg.sequence + len)
      rxt_next_ = o.seg.sequence;
  } else if (in_recovery_ && rxt_next_ == o.seg.sequence + len) {
    rxt_next_ = o.seg.sequence; // a hole retransmission: the hole goes again
    retransmit_one_ = true;
#endif
  }
}

void connection::copy_payload(const outgoing& o, std::span<std::byte> out) const noexcept {
  tx_.peek(o.payload_offset, out.first(o.payload_length));
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
