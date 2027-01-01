// tcp::connection, segment arrival: the acceptability checks, the state machine's input
// side (on_segment), the ACK (process_ack) and the data (process_data), with the
// out-of-order ranges and the duplicates a D-SACK reports.
#include <vtr/tcp/tcp.hpp>

#include <cstring>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

#if VTR_TCP_TIMESTAMPS
bool connection::timestamps_check(const segment& s, time::instant now) noexcept {
  if (!ts_on_ || s.has(flag::rst)) // a RST is processed without them (3.2, 5.3)
    return true;
  if (!s.has_ts) { // once negotiated, every other segment carries them (3.2: SHOULD drop)
    ++stats_.ts_missing;
    return false;
  }
  // R1, PAWS: a TSval older than TS.Recent is an old duplicate, unless TS.Recent is
  // more than 24 days old (5.5: the peer's clock may have wrapped its sign bit since).
  if (static_cast<std::int32_t>(s.tsval - ts_recent_) < 0 &&
      now - ts_recent_at_ <= time::seconds(24LL * 24 * 3600)) {
    ++stats_.paws_rejected;
    return false;
  }
  return true;
}
#endif

void connection::challenge(time::instant now) noexcept {
  if (limiter_ && !limiter_->allow(now)) {
    ++stats_.challenge_acks_suppressed;
    return;
  }
  ++stats_.challenge_acks;
  ack_now_ = true;
}

bool connection::acceptable(const segment& s) const noexcept {
  const std::uint32_t len = s.length();
  const std::uint32_t wnd = receive_window();
  if (len == 0)
    return wnd == 0 ? s.sequence == rcv_nxt_ : in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd);
  if (wnd == 0)
    return false;
  return in_range(s.sequence, rcv_nxt_, rcv_nxt_ + wnd) ||
         in_range(s.sequence + (len - 1), rcv_nxt_, rcv_nxt_ + wnd);
}

// A bare ACK of a peer whose probe of our shut window was refused, and which counts the
// probe's byte as sent: RFC 9293's <SEQ=SND.NXT> then lies one past the edge (lwIP sends
// such). "Special allowance should be made to accept valid ACKs" (3.10.7.4): without it
// nothing that we send would be acknowledged before the next probe. No reset, SYN, FIN or
// data is taken there, and process_ack holds the acknowledgment to RFC 5961, so a stranger
// has two numbers to guess here in place of one, where an open window gives thousands.
bool connection::behind_probe(const segment& s) const noexcept {
  if (s.sequence != rcv_nxt_ + 1) [[likely]]
    return false;
  return receive_window() == 0 && s.length() == 0 && s.has(flag::ack) && !s.has(flag::rst);
}

void connection::reset_bare(seq s) noexcept {
  rst_bare_ = true;
  rst_seq_ = s;
}

void connection::on_segment(const segment& s, time::instant now) noexcept {
  ++stats_.segments_in;
  if (state_ == state::closed)
    return;

  if (state_ == state::syn_sent) {
    const bool ack_ok = s.has(flag::ack) && s.acknowledgment > iss_ && s.acknowledgment <= snd_max_;
    if (s.has(flag::ack) && !ack_ok) {
      if (!s.has(flag::rst))
        reset_bare(s.acknowledgment); // RFC 9293 3.10.7.3
      return;
    }
    if (s.has(flag::rst)) {
      if (ack_ok)
        enter_closed(io::error::connection_refused);
      return;
    }
    if (!s.has(flag::syn))
      return;
    irs_ = s.sequence;
    rcv_nxt_ = s.sequence + 1;
    rcv_read_ = rcv_nxt_;
#if VTR_TCP_TIMESTAMPS
    // Both SYNs carried timestamps: on (RFC 7323 3.2); TS.Recent from the peer's SYN.
    ts_on_ = ts_offered_ && s.has_ts;
    ts_offered_ = ts_on_; // a SYN-ACK of a simultaneous open carries them only if on
    if (ts_on_) {
      ts_recent_ = s.tsval;
      ts_recent_at_ = now;
    }
#endif
#if VTR_TCP_SACK
    sack_on_ = sack_offered_ && s.sack_permitted; // both SYNs permitted it (RFC 2018 2)
    sack_offered_ = sack_on_;
#endif
#if VTR_TCP_ECN
    // On only for an ECN-setup SYN-ACK: ECE without CWR (RFC 3168 6.1.1). A simultaneous
    // open (a SYN without ACK) leaves it off.
    ecn_on_ = ecn_offered_ && ack_ok && s.has(flag::ece) && !s.has(flag::cwr);
    ecn_offered_ = false;
#endif
    if (s.mss)
      mss_negotiated_ = std::clamp(s.mss, std::min(cfg_.min_mss, cfg_.mss), cfg_.mss);
    update_mss();
    if (ws_offered_ && s.wscale >= 0) { // both sides offered: scaling is on (RFC 7323 2.2)
      snd_shift_ = static_cast<std::uint8_t>(s.wscale);
      rcv_shift_ = wanted_shift();
    } else {
      ws_offered_ = false;
      snd_shift_ = rcv_shift_ = 0;
    }
    cc_.init(mss_, cfg_.initial_window);
    note_activity(now);
    if (ack_ok) {
      snd_una_ = s.acknowledgment;
      if (snd_nxt_ < snd_una_)
        snd_nxt_ = snd_una_;
      snd_wnd_ = s.window; // never scaled in a SYN
      max_snd_wnd_ = snd_wnd_;
      snd_wl1_ = s.sequence;
      snd_wl2_ = s.acknowledgment;
      rto_deadline_ = time::instant::max();
      retries_ = 0;
      if (rtt_active_) {
        rtt_active_ = false;
        have_rtt_ = false; // the first sample sets SRTT (RFC 6298 2.2)
        rtt_sample(now - rtt_start_);
      }
      after_handshake_timeout();
      state_ = state::established;
      established_once_ = true;
      if (fin_queued_)
        state_ = state::fin_wait_1;
    } else {
      state_ = state::syn_received; // simultaneous open: resend SYN as SYN-ACK
      snd_nxt_ = iss_;
    }
    ack_now_ = true;
    return;
  }

  // Synchronized states (and SYN-RECEIVED).
  // The peer's SYN again in SYN-RECEIVED: our SYN-ACK was lost, so send it again. This
  // comes before the acceptability test, which a SYN at IRS (below RCV.NXT) always fails:
  // a bare ACK in its place is dropped by a peer in SYN-SENT.
  if (state_ == state::syn_received && s.has(flag::syn) && !s.has(flag::rst) && !s.has(flag::ack) &&
      s.sequence + 1 == rcv_nxt_) {
    snd_nxt_ = iss_;
    return;
  }
#if VTR_TCP_TIMESTAMPS
  // RFC 7323 5.3 R1, before the acceptability test: an old duplicate is answered with an
  // ACK and dropped; a segment without timestamps on a connection that has them is
  // dropped silently (3.2).
  if (!timestamps_check(s, now)) {
    if (s.has_ts) {
      ack_now_ = true;
#if VTR_TCP_SACK
      note_old_duplicate(s);
#endif
    }
    return;
  }
#endif
  const bool ok = acceptable(s);
  const bool zero_window_ack_only = !ok && (at_shut_window(s) || behind_probe(s));
  if (!ok && !zero_window_ack_only) {
    if (!s.has(flag::rst)) {
      ack_now_ = true;
#if VTR_TCP_SACK
      note_old_duplicate(s);
#endif
      if (state_ == state::time_wait && s.has(flag::fin))
        time_wait_deadline_ = now + cfg_.time_wait;
    }
    return;
  }
#if VTR_TCP_TIMESTAMPS
  // RFC 7323 4.3: TS.Recent follows the segment that the ACK we last sent covers, so the
  // echo measures the RTT including any delay of our ACK and a delayed ACK echoes the
  // earliest segment it acknowledges.
  if (ts_on_ && !s.has(flag::rst) && static_cast<std::int32_t>(s.tsval - ts_recent_) >= 0 &&
      s.sequence <= last_ack_sent_) {
    ts_recent_ = s.tsval;
    ts_recent_at_ = now;
  }
#endif
  if (s.has(flag::rst)) {
    if (s.sequence == rcv_nxt_) {
      enter_closed(state_ == state::syn_received && !established_once_
                       ? io::error::connection_refused
                       : io::error::connection_reset);
    } else {
      challenge(now); // RFC 5961 3.2
    }
    return;
  }
  if (s.has(flag::syn)) {
    challenge(now); // RFC 5961 4.2 (a retransmitted SYN in SYN-RECEIVED is handled above)
    return;
  }
  if (!s.has(flag::ack))
    return;
#if VTR_TCP_ECN
  // RFC 3168 6.1.3: after a CE mark, every ACK carries ECE until a segment with CWR
  // arrives (a CE on that segment starts it again). The first is sent at once.
  if (ecn_on_) {
    if (s.has(flag::cwr))
      ece_pending_ = false;
    if (s.ecn == ecn::ce) {
      ++stats_.ecn_ce_received;
      if (!ece_pending_)
        ack_now_ = true;
      ece_pending_ = true;
    }
  }
#endif
  note_activity(now);
  if (!process_ack(s, now))
    return;
  if (state_ == state::closed || state_ == state::syn_received)
    return;
  if (zero_window_ack_only) {
    if (!(s.payload.empty() && s.has(flag::fin))) {
      note_urgent(s); // RFC 9293 MUST-66: URG is processed even with a zero window
      // Data we have no room for (a window probe) is answered at once with the current
      // window (RFC 9293 3.10.7.4, RFC 1122 4.2.2.17), so the peer keeps probing rather
      // than counting its probes unanswered.
      if (!s.payload.empty())
        ack_now_ = true;
      return;
    }
    // A FIN without data needs no buffer space: accept it, as Linux does, rather than
    // leave the peer retransmitting it until the window opens.
  }
  process_data(s, now);
  if (state_ == state::time_wait && s.has(flag::fin)) {
    ack_now_ = true;
    time_wait_deadline_ = now + cfg_.time_wait;
  }
  if (fin_received_ && state_ != state::time_wait && state_ != state::close_wait &&
      state_ != state::last_ack && state_ != state::closing) {
    // FIN accepted during this segment: move along.
    if (state_ == state::established)
      state_ = state::close_wait;
    else if (state_ == state::fin_wait_1)
      state_ = state::closing;
    else if (state_ == state::fin_wait_2)
      enter_time_wait(now);
  }
}

// RFC 6298 5.7: a SYN (or SYN-ACK) that timed out leaves no RTT sample (Karn) and a
// backed-off RTO; when data transmission begins, the RTO is re-initialized to 3 s if the
// initial RTO was shorter.
void connection::after_handshake_timeout() noexcept {
  if (!syn_timed_out_)
    return;
  syn_timed_out_ = false;
  cc_.init(mss_, 1); // RFC 5681 3.1: one segment after a lost SYN or SYN-ACK
  if (!have_rtt_ && cfg_.rto_initial < time::seconds(3)) {
    rto_ = time::seconds(3);
    stats_.rto = rto_;
  }
}

bool connection::process_ack(const segment& s, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  if (state_ == state::syn_received) {
    if (!(snd_una_ < a && a <= snd_max_)) {
      reset_bare(a); // RFC 9293 3.10.7.4; the connection stays in SYN-RECEIVED
      return false;
    }
    state_ = state::established;
    established_once_ = true;
    if (fin_queued_)
      state_ = state::fin_wait_1;
  }
  // RFC 5961 5.2: acceptable ACKs lie in [SND.UNA - MAX.SND.WND, SND.NXT]; anything else
  // (including RFC 9293's "ACK of something not yet sent") is dropped with a challenge ACK.
  if (a > snd_max_ || a < snd_una_ - max_snd_wnd_) {
    challenge(now);
    return false;
  }
  [[maybe_unused]] const std::uint32_t flight_before = flight();
  [[maybe_unused]] const seq una_before = snd_una_;
#if VTR_TCP_RACK
  if (rack_on()) { // before the scoreboard takes this ACK's blocks: what is newly delivered
    rack_on_ack(s, snd_una_, now);
    rack_adapt(s, snd_una_);
  }
#endif
#if VTR_TCP_SACK
  if (sack_on_)
    sack_update(s);
#endif
  [[maybe_unused]] bool echo = false;
#if VTR_TCP_ECN
  // An ECN echo (RFC 3168 6.1.2): the window is halved as for a loss, once a window (a
  // loss already cut it while in recovery, and a timeout, until what it found outstanding
  // is acknowledged), and our next new data says so with CWR. An ACK carrying ECE grows
  // nothing, cut or not.
  if (ecn_on_ && s.has(flag::ece)) {
    echo = true;
    if (a >= ecn_recover_) {
      if (!in_recovery_) {
        cc_.on_congestion_echo(flight(), mss_);
        ++stats_.ecn_reductions;
      }
      ecn_note_cut();
      cwr_pending_ = true;
    }
  }
#endif
  const std::uint32_t seg_wnd = std::uint32_t{s.window} << snd_shift_;
  const bool window_changed = seg_wnd != snd_wnd_;
  // cwnd grows only while it limits the sender: the flight this ACK answers is at least
  // half of it (RFC 7661 4's validated window; RFC 5681 2.1 leaves the check open). A
  // sender limited by its application or the peer's window would otherwise grow cwnd
  // without bound.
  const bool cwnd_limited = 2 * std::uint64_t{flight()} >= cc_.window();
  if (a > snd_una_) {
    ack_new_data(s, cwnd_limited && !echo, now);
  } else if (a == snd_una_ && s.payload.empty() && !s.has(flag::syn) && !s.has(flag::fin) &&
             !window_changed && seg_wnd > 0 && flight() > 0) {
    // A zero window's ACK (a refused probe) is no sign of loss and counts as no duplicate.
    ack_duplicate(a, now);
  }
#if VTR_TCP_RACK
  if (rack_on())
    rack_process_ack(s, flight_before, una_before, now);
#endif
  ack_update_window(s, seg_wnd);
#if VTR_TCP_RACK
  if (rack_on()) { // after the window and the RTO are settled
    rack_arm(now);
    tlp_arm(now);
  }
#endif
  // FIN acknowledged?
  const bool fin_acked = fin_sent_ && snd_una_ == data_end() + 1;
  if (fin_acked) {
    if (state_ == state::fin_wait_1) {
      state_ = state::fin_wait_2;
      if (orphaned_)
        enter_orphan_wait(now);
    } else if (state_ == state::closing)
      enter_time_wait(now);
    else if (state_ == state::last_ack)
      enter_closed(std::nullopt);
  }
  // Urgent data we sent is acknowledged: stop flagging segments.
  if (snd_urgent_ && snd_una_ >= snd_up_)
    snd_urgent_ = false;
  return true;
}

// An ACK of new data (process_ack): what it acknowledges leaves the send buffer, an RTT
// sample, the RTO restarted, and the congestion window grown (`grow`: cwnd limited the
// sender and no ECN echo) or recovery advanced.
void connection::ack_new_data(const segment& s, bool grow, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  // The SYN's sequence number is not data: its ACK grows no window (RFC 5681 3.1).
  const std::uint32_t acked = static_cast<std::uint32_t>(a - snd_una_) - (snd_una_ == iss_);
  // Data bytes acknowledged.
  seq data_ack = a > data_end() ? data_end() : a;
  if (data_ack > data_seq_) {
    const auto n = static_cast<std::uint32_t>(data_ack - data_seq_);
    tx_.consume(n);
    data_seq_ += n;
  }
  snd_una_ = a;
  if (snd_nxt_ < snd_una_)
    snd_nxt_ = snd_una_;
  if (rtt_active_ && a > rtt_seq_) {
    rtt_active_ = false;
    rtt_sample(now - rtt_start_);
#if VTR_TCP_TIMESTAMPS
    ts_rtt_seq_ = snd_max_;
  } else if (ts_on_ && s.tsecr != 0 && a > ts_rtt_seq_) {
    // No timed segment (Karn's rule stopped the timer on a retransmission, or none was
    // timed): the echoed timestamp names the transmission it answers, so it gives a
    // sample anyway (RFC 7323 4.1), once a window, at the clock's 1 ms resolution.
    const auto ms = static_cast<std::int32_t>(ts_clock(now) - s.tsecr);
    if (ms >= 0) {
      rtt_sample(time::milliseconds(ms));
      ts_rtt_seq_ = snd_max_;
    }
#endif
  }
  after_handshake_timeout();
  retries_ = 0;
  rto_deadline_ = flight() == 0 ? time::instant::max() : now + rto_;
  if (in_recovery_) {
    if (a >= recover_) {
      in_recovery_ = false;
      cc_.on_recovery_exit();
    } else {
      retransmit_one_ = true; // NewReno partial ACK (RFC 6582 3.2 step 5)
      cc_.on_partial_ack(acked, mss_);
    }
  } else if (acked > 0 && grow) {
    cc_.on_ack(acked, mss_, max_snd_wnd_, now, srtt_);
  }
  // The marks of the last loss and the last ECN cut, once passed, go along with SND.UNA:
  // left 2 GiB behind, they would compare as ahead of it, and nothing would start recovery.
  if (recover_ < a)
    recover_ = a;
#if VTR_TCP_ECN
  if (ecn_recover_ < a)
    ecn_recover_ = a;
#endif
  dup_acks_ = 0;
}

// A duplicate ACK of `a`, SND.UNA (process_ack): fast retransmit on the third (or on
// IsLost with SACK), and in recovery each one clocks out a segment.
void connection::ack_duplicate(seq a, [[maybe_unused]] time::instant now) noexcept {
  ++stats_.dup_acks;
  if (++dup_acks_ == 1)
    flight_at_dup_ = flight();
  // After a timeout, duplicate ACKs below `recover` come from the go-back-N
  // retransmissions and start no fast retransmit (RFC 6582 3.2 step 2).
  bool lost = dup_acks_ == 3;
  bool clocked = dup_acks_ > 3;
#if VTR_TCP_SACK
  // RFC 6675 5: with SACK, loss is also declared once more than two segments' worth
  // above SND.UNA has been SACKed (IsLost), and every duplicate ACK in recovery clocks
  // out a segment: the next lost hole if there is one, else (by inflation) new data.
  if (sack_on_) {
    lost = lost || sack_lost(snd_una_);
    clocked = true;
  }
#endif
#if VTR_TCP_RACK
  if (rack_only(snd_una_))
    lost = false; // rack_process_ack, for this same ACK, decides
#endif
  if (lost && !in_recovery_ && a >= recover_) {
    enter_recovery();
  } else if (clocked && in_recovery_) {
#if VTR_TCP_SACK
    if (sack_on_ && next_hole(rxt_next_, now).second > 0)
      retransmit_one_ = true; // a hole goes in the place of new data: no inflation
    else
#endif
      cc_.on_dup_ack_in_recovery(mss_, max_snd_wnd_);
  }
}

#if VTR_TCP_RACK
// RACK-TLP's part of an ACK (process_ack, with RACK on), after the cumulative and
// duplicate ACK handling: the end of a tail loss probe's episode, and recovery for what
// RACK finds lost. `flight_before` and `una_before` are from before this ACK.
void connection::rack_process_ack(const segment& s, std::uint32_t flight_before, seq una_before,
                                  time::instant now) noexcept {
  const seq a = s.acknowledgment;
  // A tail loss probe's episode (RFC 8985 7.4.2, TLP_process_ack), once its sequence is
  // acknowledged: a probe of new data, or one reported as a duplicate (a D-SACK, RFC
  // 2883, ending at the probe's end; it lies at or below the ACK since the ACK covers
  // that end), repaired nothing. An ACK past the probe without one: the probe repaired
  // a loss, and the window is cut as for one. An ACK of exactly the probe's end may be
  // the original's, merely late (the receiver has not seen the probe yet): the episode
  // waits for the next ACK, ending without a cut on a duplicate ACK with no SACK
  // blocks (both arrived; the receiver reports no D-SACK).
  if (tlp_out_ && a >= tlp_end_) {
    bool dsack = false;
    for (unsigned b = 0; b < s.sack_count; ++b)
      dsack |= s.sack[b].end == tlp_end_ && s.sack[b].begin < s.sack[b].end;
    if (!tlp_retx_ || dsack) {
      tlp_out_ = false;
    } else if (a > tlp_end_) {
      tlp_out_ = false;
      cc_.on_congestion_echo(flight_before, mss_);
      ++stats_.tlp_recoveries;
    } else if (a == una_before && s.sack_count == 0 && s.payload.empty()) {
      tlp_out_ = false;
    }
  }
  // RACK found a loss on this ACK (RFC 8985 6.2 step 5): recovery, as for three
  // duplicates.
  if (!in_recovery_ && a >= recover_ && flight() > 0) {
    const auto [at, n] = next_hole(snd_una_, now);
    if (n > 0) {
      const bool by_rack = rack_lost(at, now);
      enter_recovery();
      if (by_rack)
        ++stats_.rack_recoveries;
    }
  } else if (in_recovery_ && next_hole(rxt_next_, now).second > 0) {
    retransmit_one_ = true; // a resent hole lost again, or a hole any ACK showed lost
  }
}
#endif

// The send window from an acceptable ACK (process_ack) whose window field, scaled, is
// `seg_wnd`; a window that closes with data or a FIN outstanding goes to the persist timer.
void connection::ack_update_window(const segment& s, std::uint32_t seg_wnd) noexcept {
  const seq a = s.acknowledgment;
  // The peer answers: a zero window held open this way stays open (RFC 1122 4.2.2.17).
  probes_unanswered_ = 0;
  // Window update (RFC 9293 3.10.7.4). An ACK behind a refused probe counts as one at the
  // probe: the probe's byte comes again under its old number, with a newer window.
  const seq at = behind_probe(s) ? rcv_nxt_ : s.sequence;
  if (snd_wl1_ < at || (snd_wl1_ == at && snd_wl2_ <= a)) {
    // Reopened with a probe unacknowledged: the probe byte goes again with what follows it,
    // and a FIN sent as the probe goes again under the RTO (no timer guards it otherwise:
    // a lost one left the connection in FIN-WAIT-1 for good; M3 review M3N-1).
    if (snd_wnd_ == 0 && seg_wnd > 0 && snd_nxt_ > snd_una_ &&
        (snd_una_ < data_end() || (fin_sent_ && snd_una_ == data_end())))
      snd_nxt_ = snd_una_;
    snd_wnd_ = seg_wnd;
    max_snd_wnd_ = std::max(max_snd_wnd_, snd_wnd_);
    snd_wl1_ = at;
    snd_wl2_ = a;
    if (snd_wnd_ > 0) {
      persist_deadline_ = time::instant::max();
      persist_backoff_ = 0;
    }
  }
  // A closed window with data or a FIN outstanding (a probe, or segments the peer shrank
  // its window under) goes to the persist timer: they are resent from SND.UNA once the
  // window opens, and the RTO, which would count the peer's refusals as losses, stops.
  if (snd_wnd_ == 0 && snd_nxt_ > snd_una_ &&
      (snd_una_ < data_end() || (fin_sent_ && snd_una_ == data_end()))) {
    snd_nxt_ = snd_una_;
    rto_deadline_ = time::instant::max();
    retries_ = 0;
    rtt_active_ = false;
  }
}

void connection::on_data_received(bool full_sized, bool immediate, time::instant now) noexcept {
  if (immediate || cfg_.quickack) {
    ack_now_ = true;
    return;
  }
  if (full_sized && ++unacked_segments_ >= 2) {
    ack_now_ = true; // at least every second full-sized segment (RFC 5681 4.2)
    return;
  }
  if (delack_deadline_ == time::instant::max()) {
    delack_deadline_ = now + cfg_.delayed_ack;
    ++stats_.delayed_acks;
  }
}

void connection::note_urgent(const segment& s) noexcept {
  if (!s.has(flag::urg) ||
      (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2))
    return;
  // RFC 9293 3.10.7.4: RCV.UP <- max(RCV.UP, SEG.UP); data stays inline (RFC 6093).
  const seq up = s.sequence + s.urgent;
  if (!rcv_urgent_ || up > rcv_up_) {
    rcv_up_ = up;
    rcv_urgent_ = true;
    ++stats_.urgent_marks;
  }
}

// Records buffered out-of-order data. Ranges that touch or overlap it are absorbed (all of
// them: one segment can bridge two). When the set is full the ranges nearest rcv_nxt are
// kept, since they are delivered first: the farthest gives way, or the new range is not
// tracked if it is the farthest; with SACK the new range is never tracked (no reported
// range is forgotten, track_range). Untracked bytes stay in the ring but count for nothing;
// the peer sends them again and in-order data overwrites them.
void connection::erase_range(unsigned i) noexcept {
  for (; i + 1 < range_count_; ++i) // keeps the recency order
    ranges_[i] = ranges_[i + 1];
  --range_count_;
}

// The merged range goes last: the most recently updated, which SACK reports first.
void connection::track_range(range r) noexcept {
  for (unsigned i = 0; i < range_count_;) {
    if (r.begin <= ranges_[i].end && ranges_[i].begin <= r.end) {
      r.begin = std::min(r.begin, ranges_[i].begin);
      r.end = std::max(r.end, ranges_[i].end);
      erase_range(i);
      continue;
    }
    ++i;
  }
  if (range_count_ < max_ranges) {
    ranges_[range_count_++] = r;
    return;
  }
  unsigned far = 0;
  for (unsigned i = 1; i < range_count_; ++i)
    if (ranges_[i].begin > ranges_[far].begin)
      far = i;
  ++stats_.ranges_dropped; // one range's data forgotten either way
#if VTR_TCP_SACK
  // With SACK every range has been reported: forgetting one would be reneging (RFC 2018
  // 8), and the sender, which keeps SACKed data SACKed, would resend it only after its
  // RTO. The new data is forgotten instead: never SACKed, it is resent as a hole.
  if (sack_on_)
    return;
#endif
  if (r.begin < ranges_[far].begin) {
    erase_range(far);
    ranges_[range_count_++] = r;
  }
}

#if VTR_TCP_SACK
// RFC 2883 4: the first duplicate since the last ACK is the one reported.
void connection::note_duplicate(seq begin, seq end) noexcept {
  if (sack_on_ && begin < end && dsack_.begin == dsack_.end)
    dsack_ = {begin, end};
}

// A dropped segment whose data all lies below RCV.NXT: received before (4.1.1).
void connection::note_old_duplicate(const segment& s) noexcept {
  const seq end = s.sequence + static_cast<std::uint32_t>(s.payload.size());
  if (!s.payload.empty() && end <= rcv_nxt_)
    note_duplicate(s.sequence, end);
}
#endif

void connection::process_data(const segment& s, time::instant now) noexcept {
  if (state_ != state::established && state_ != state::fin_wait_1 && state_ != state::fin_wait_2)
    return;
  note_urgent(s);
  std::span<const std::byte> p = s.payload;
  seq sq = s.sequence;
  const seq fin_seq = s.sequence + static_cast<std::uint32_t>(s.payload.size());
  if (!p.empty()) {
    // Immediate ACK for anything not simply the next in-order data (RFC 5681 4.2: out of
    // order, duplicate, or filling a hole).
    const bool in_order = sq == rcv_nxt_ && range_count_ == 0;
    // "Full-sized" is the peer's sending MSS, which is not ours (`mss_`): it is estimated
    // as the largest segment received, up to the MSS we advertised, from 536 bytes.
    rcv_mss_ =
        std::max(rcv_mss_, static_cast<std::uint16_t>(std::min<std::size_t>(p.size(), cfg_.mss)));
    on_data_received(p.size() >= rcv_mss_, !in_order, now);
#if VTR_TCP_SACK
    // D-SACK (RFC 2883 4.1): the part received before, below RCV.NXT or in a range held.
    {
      const seq end = sq + static_cast<std::uint32_t>(p.size());
      if (sq < rcv_nxt_)
        note_duplicate(sq, std::min(end, rcv_nxt_));
      for (unsigned i = 0; i < range_count_; ++i)
        note_duplicate(std::max(sq, ranges_[i].begin), std::min(end, ranges_[i].end));
    }
#endif
    if (sq < rcv_nxt_) {
      const auto skip = static_cast<std::uint32_t>(rcv_nxt_ - sq);
      p = skip >= p.size() ? std::span<const std::byte>{} : p.subspan(skip);
      sq = rcv_nxt_;
    }
    const auto off = static_cast<std::uint32_t>(sq - rcv_nxt_);
    const std::size_t room = rx_.free();
    if (!p.empty() && off < room) {
      p = p.first(std::min<std::size_t>(p.size(), room - off));
      // CLOSE discarded the application's read side: report accepted data loss
      // rather than acknowledging bytes nobody can read (RFC 9293 3.6.1 SHLD-3).
      if (orphaned_) {
        abort();
        return;
      }
      if (off == 0) {
        if (rx_.size() == 0 && range_count_ == 0 && !sink_.empty()) {
          const std::size_t n = std::min(p.size(), sink_.size());
          std::memcpy(sink_.data(), p.data(), n);
          sink_ = sink_.subspan(n);
          sunk_ += n;
          stats_.direct_bytes += n;
          rcv_nxt_ += static_cast<std::uint32_t>(n);
          p = p.subspan(n);
        }
        rcv_nxt_ += static_cast<std::uint32_t>(rx_.push(p));
      } else {
        ++stats_.out_of_order;
        rx_.write_at(rx_.size() + off, p);
        track_range({sq, sq + static_cast<std::uint32_t>(p.size())});
      }
      // Pull in buffered out-of-order ranges that are now contiguous.
      for (bool progress = true; progress;) {
        progress = false;
        for (unsigned i = 0; i < range_count_; ++i) {
          if (ranges_[i].begin <= rcv_nxt_) {
            if (ranges_[i].end > rcv_nxt_) {
              const auto extra = static_cast<std::uint32_t>(ranges_[i].end - rcv_nxt_);
              rx_.grow(extra);
              rcv_nxt_ += extra;
            }
            erase_range(i);
            progress = true;
            break;
          }
        }
      }
    }
  }
  if (s.has(flag::fin)) {
    ack_now_ = true;
    if (fin_seq == rcv_nxt_) {
      rcv_nxt_ += 1;
      fin_received_ = true;
    } else if (fin_seq > rcv_nxt_) {
      ooo_fin_ = true;
      ooo_fin_seq_ = fin_seq;
    }
  }
  if (ooo_fin_ && !fin_received_ && ooo_fin_seq_ == rcv_nxt_) {
    rcv_nxt_ += 1;
    fin_received_ = true;
    ooo_fin_ = false;
  }
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
