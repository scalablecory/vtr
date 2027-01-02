// tcp::connection, time: the RTT estimate and RTO (RFC 6298), keepalive, and the timers'
// expiry (on_timer: delayed ACK, keepalive, tail loss probe, RTO, RACK's reordering
// timer, persist).
#include <vtr/tcp/tcp.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

void connection::rtt_sample(time::duration r) noexcept {
  if (!have_rtt_) {
    srtt_ = r;
    rttvar_ = time::duration{r.ns / 2};
    have_rtt_ = true;
  } else {
    const std::int64_t diff = srtt_.ns > r.ns ? srtt_.ns - r.ns : r.ns - srtt_.ns;
    rttvar_ = time::duration{(3 * rttvar_.ns + diff) / 4};
    srtt_ = time::duration{(7 * srtt_.ns + r.ns) / 8};
  }
  rto_ = std::clamp(srtt_ + std::max(time::milliseconds(1), time::duration{4 * rttvar_.ns}),
                    cfg_.rto_min, cfg_.rto_max);
  stats_.srtt = srtt_;
  stats_.rto = rto_;
  window_.round_trip(r);
}

void connection::note_activity(time::instant now) noexcept {
  keepalive_sent_ = 0;
  // In every state from the handshake to the last ACK, but not where another limit ends the
  // connection: TIME-WAIT, and an orphan's FIN-WAIT-2 (both run time_wait_deadline_).
  if (cfg_.keepalive && state_ != state::closed && time_wait_deadline_ == time::instant::max())
    keepalive_deadline_ = now + cfg_.keepalive_idle;
}

void connection::stop_timers() noexcept {
  rto_deadline_ = persist_deadline_ = time_wait_deadline_ = time::instant::max();
  delack_deadline_ = keepalive_deadline_ = time::instant::max();
#if VTR_TCP_PACING
  pace_deadline_ = time::instant::max();
#endif
#if VTR_TCP_RACK
  rack_deadline_ = tlp_deadline_ = time::instant::max();
#endif
}

void connection::set_keepalive(bool on, time::instant now) noexcept {
  cfg_.keepalive = on;
  keepalive_deadline_ = time::instant::max();
  note_activity(now);
}

void connection::on_timer(time::instant now) noexcept {
  if (now >= time_wait_deadline_) {
    enter_closed(std::nullopt);
    return;
  }
  if (now >= delack_deadline_) {
    delack_deadline_ = time::instant::max();
    ack_now_ = true;
  }
#if VTR_TCP_PACING
  if (now >= pace_deadline_) // the held data may go now (next_output)
    pace_deadline_ = time::instant::max();
#endif
  if (now >= keepalive_deadline_) {
    // Only an idle connection is probed (RFC 9293 3.8.4), and only it ends here: what is
    // sent or waits to be has the retransmission and persist timers to decide.
    if (!idle()) {
      keepalive_deadline_ = now + cfg_.keepalive_idle;
    } else if (keepalive_sent_ >= cfg_.keepalive_probes) {
      rst_now_ = true;
      enter_closed(io::error::timed_out);
      return;
    } else {
      keepalive_now_ = true; // next_output counts it once it goes
      keepalive_deadline_ = now + cfg_.keepalive_interval;
    }
  }
#if VTR_TCP_RACK
  if (now >= tlp_deadline_) {
    // The probe timeout (RFC 8985 7.3), before the RTO it may share an expiry with: one
    // segment goes to draw an ACK (with SACK blocks that RACK can act on), and the RTO
    // restarts behind it. (tlp_arm's conditions hold: only an ACK changes them, and it
    // arms the timer again.)
    tlp_deadline_ = time::instant::max();
    tlp_now_ = true;
    rto_deadline_ = now + rto_;
  }
#endif
  if (now >= rto_deadline_) {
    if (flight() == 0) {
      rto_deadline_ = time::instant::max();
    } else {
      ++retries_;
      const bool syn_state = state_ == state::syn_sent || state_ == state::syn_received;
      syn_timed_out_ |= syn_state;
      if (retries_ > (syn_state ? cfg_.max_syn_retransmissions : cfg_.max_retransmissions)) {
        if (!syn_state)
          rst_now_ = true;
        enter_closed(soft_error_.value_or(io::error::timed_out));
        return;
      }
      ++stats_.timeouts;
      // A path that drops full-sized segments without the ICMP that would say so (RFC 2923
      // 2.1): after repeated timeouts with such segments outstanding, send small ones.
      constexpr std::uint16_t min_mss = 536;
      if (!syn_state && cfg_.black_hole_timeouts > 0 && retries_ >= cfg_.black_hole_timeouts &&
          mss_ > min_mss && flight() > min_mss) {
        mss_path_ = min_mss;
        const std::uint16_t was = mss_;
        update_mss();
        cc_.on_mss_decrease(was, mss_);
        mss_reduced_ = true;
        ++stats_.mss_decreases;
        ++stats_.black_holes;
      }
      cc_.on_timeout(flight(), mss_);
#if VTR_TCP_ECN
      ecn_note_cut();
#endif
#if VTR_TCP_SACK
      // RFC 2018 8: the receiver may have discarded what it SACKed (reneged); after a
      // timeout the scoreboard is cleared and everything from SND.UNA goes again.
      if (sacked_count_ > 0)
        ++stats_.sack_cleared;
      sacked_count_ = 0;
      rxt_next_ = snd_una_;
#endif
#if VTR_TCP_RACK
      // Everything from SND.UNA goes again (go-back-N), each send replacing its record;
      // RACK starts no recovery before `recover`.
      rack_deadline_ = tlp_deadline_ = time::instant::max();
      tlp_out_ = tlp_now_ = false;
#endif
      in_recovery_ = false;
      recover_ = snd_max_; // RFC 6582 3.2 step 4
      dup_acks_ = 0;
      snd_nxt_ = snd_una_;
      rtt_active_ = false; // Karn
      rto_ = std::min(time::duration{rto_.ns * 2}, cfg_.rto_max);
      stats_.rto = rto_;
      rto_deadline_ = now + rto_;
    }
  }
#if VTR_TCP_RACK
  if (now >= rack_deadline_) {
    // The reordering timer (RFC 8985 6.3): what it waited for is now lost.
    rack_deadline_ = time::instant::max();
    if (rack_on() && flight() > 0) {
      const auto [at, n] = next_hole(in_recovery_ ? rxt_next_ : snd_una_, now);
      if (n > 0 && !in_recovery_ && !(snd_una_ < recover_)) {
        enter_recovery();
        if (rack_lost(at, now))
          ++stats_.rack_recoveries;
      } else if (n > 0 && in_recovery_) {
        retransmit_one_ = true;
      }
      rack_arm(now);
    }
  }
#endif
  if (now >= persist_deadline_ && idle()) {
    // The window closed behind the last of what was sent: nothing is left to probe with.
    persist_deadline_ = time::instant::max();
    persist_backoff_ = 0;
  } else if (now >= persist_deadline_) {
    // RFC 1122 4.2.2.17 keeps the window open only while the receiver answers the probes.
    // A peer that stops answering is gone: after as many unanswered probes as
    // retransmissions (R2), the connection is reset, as Linux does (tcp_retries2).
    if (probes_unanswered_ >= cfg_.max_retransmissions) {
      ++stats_.timeouts;
      rst_now_ = true;
      enter_closed(io::error::timed_out);
      return;
    }
    probe_now_ = true; // next_output counts it once it goes
    // An unanswered FIN probe goes again from SND.UNA (a data probe re-sends from there
    // by itself).
    if (snd_wnd_ == 0 && fin_sent_ && snd_una_ == data_end() && snd_nxt_ > snd_una_)
      snd_nxt_ = snd_una_;
    ++persist_backoff_;
    const unsigned shift = std::min(persist_backoff_, 7u);
    persist_deadline_ =
        now + std::min(time::duration{cfg_.persist_min.ns << shift}, time::seconds(60));
  }
}

time::instant connection::next_deadline() const noexcept {
  return std::min({rto_deadline_, persist_deadline_, time_wait_deadline_, delack_deadline_,
                   keepalive_deadline_
#if VTR_TCP_PACING
                   ,
                   pace_deadline_
#endif
#if VTR_TCP_RACK
                   ,
                   rack_deadline_, tlp_deadline_
#endif
  });
}

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
