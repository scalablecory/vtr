// tcp::connection, loss recovery: the SACK scoreboard of what the peer reports (RFC 6675
// holes), fast recovery's entry, and RACK-TLP (RFC 8985: the transmission log, loss by
// time, the reordering and probe timers' arming).
#include <vtr/tcp/tcp.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

#if VTR_TCP_SACK
void connection::sack_update(const segment& s) noexcept {
  // What this ACK (or SND.UNA) passed is no longer on the scoreboard.
  const seq una = s.acknowledgment > snd_una_ ? s.acknowledgment : snd_una_;
  unsigned n = 0;
  for (unsigned i = 0; i < sacked_count_; ++i) {
    sacked_range r = sacked_[i];
    if (r.end <= una)
      continue;
    if (r.begin < una)
      r.begin = una;
    sacked_[n++] = r;
  }
  sacked_count_ = n;
  for (unsigned b = 0; b < s.sack_count; ++b) {
    sacked_range r{s.sack[b].begin, s.sack[b].end};
    // Only blocks within what is outstanding (a D-SACK below the ACK, RFC 2883, or a
    // forged block beyond SND.MAX, says nothing about holes).
    if (!(r.begin < r.end) || r.end <= una || r.end > snd_max_)
      continue;
    if (r.begin < una)
      r.begin = una;
    // Merge with what it touches, then insert in order.
    for (unsigned i = 0; i < sacked_count_;) {
      if (r.begin <= sacked_[i].end && sacked_[i].begin <= r.end) {
        r.begin = std::min(r.begin, sacked_[i].begin);
        r.end = std::max(r.end, sacked_[i].end);
        for (unsigned j = i; j + 1 < sacked_count_; ++j)
          sacked_[j] = sacked_[j + 1];
        --sacked_count_;
        continue;
      }
      ++i;
    }
    unsigned at = 0;
    while (at < sacked_count_ && sacked_[at].begin < r.begin)
      ++at;
    if (sacked_count_ == max_sacked) {
      if (at == max_sacked)
        continue;      // above all four kept: the lowest holes matter first
      --sacked_count_; // the highest range goes
    }
    for (unsigned j = sacked_count_; j > at; --j)
      sacked_[j] = sacked_[j - 1];
    sacked_[at] = r;
    ++sacked_count_;
  }
}

std::uint32_t connection::sacked_above(seq x) const noexcept {
  std::uint32_t n = 0;
  for (unsigned i = 0; i < sacked_count_; ++i)
    if (sacked_[i].end > x)
      n += static_cast<std::uint32_t>(sacked_[i].end - std::max(sacked_[i].begin, x));
  return n;
}

std::pair<seq, std::uint32_t> connection::next_hole(seq rxt_mark,
                                                    time::instant now) const noexcept {
  const seq end = data_end();
  // Holes are the gaps between SND.UNA and the scoreboard's ranges, up to the highest
  // SACKed byte; RACK also looks above it, up to SND.MAX.
  seq limit = sacked_count_ ? sacked_[sacked_count_ - 1].end : snd_una_;
#if VTR_TCP_RACK
  if (rack_on())
    limit = snd_max_;
#endif
  if (end < limit)
    limit = end;
  // Where `lost` can change inside a hole: the mark, and with RACK the end of each logged
  // transmission. The first byte of each piece stands for the piece (one not logged
  // stands for what follows it up to the next end: never lost by RACK, conservatively).
  auto next_edge = [&](seq x, seq stop) {
    seq e = stop;
    if (x < rxt_mark && rxt_mark < e)
      e = rxt_mark;
#if VTR_TCP_RACK
    for (unsigned i = 0; i < xmit_count_; ++i)
      if (x < xmit_[i].end && xmit_[i].end < e)
        e = xmit_[i].end;
#endif
    return e;
  };
  auto lost = [&](seq x) {
#if VTR_TCP_RACK
    if (rack_on() && rack_lost(x, now))
      return true;
    if (rack_only(x))
      return false;
#else
    (void)now;
#endif
    return !(x < rxt_mark) && sack_lost(x);
  };
  seq x = snd_una_;
  unsigned i = 0;
  while (x < limit) {
    // Skip what is SACKed.
    while (i < sacked_count_ && !(x < sacked_[i].end))
      ++i;
    if (i < sacked_count_ && !(x < sacked_[i].begin)) {
      x = sacked_[i].end;
      continue;
    }
    const seq stop = i < sacked_count_ && sacked_[i].begin < limit ? sacked_[i].begin : limit;
    const seq e = next_edge(x, stop);
    if (lost(x))
      return {x, std::min(static_cast<std::uint32_t>(e - x), payload_max())};
    x = e;
  }
  return {x, 0};
}
#endif

void connection::enter_recovery() noexcept {
  // Limited transmit's segments are not counted (RFC 5681 3.2 step 2).
  cc_.on_triple_dup_ack(dup_acks_ > 0 ? flight_at_dup_ : flight(), mss_);
#if VTR_TCP_RACK
  // The window opens by the three segments whose duplicate ACKs brought recovery (RFC 5681
  // 3.2 step 3). After RACK's wait more have left the network, and it opens by them all.
  if (const std::uint32_t left = sacked_above(snd_una_); rack_only(snd_una_) && left > 3u * mss_)
    cc_.on_dup_ack_in_recovery(left - 3u * mss_, max_snd_wnd_);
#endif
  in_recovery_ = true;
  recover_ = snd_max_;
  retransmit_one_ = true;
#if VTR_TCP_SACK
  rxt_next_ = snd_una_;
#endif
#if VTR_TCP_RACK
  // No probes in recovery (RFC 8985 7.2); a probe's episode ends in it, the window being
  // cut here already.
  tlp_deadline_ = time::instant::max();
  tlp_out_ = tlp_now_ = false;
  rxt_begin_ = snd_una_;
#endif
  ++stats_.fast_retransmits;
}

#if VTR_TCP_RACK
void connection::xmit_note(seq begin, seq end, time::instant at, bool retx) noexcept {
  if (!(begin < end))
    return;
  // A byte's latest transmission is the one that counts: older records give way. A record
  // the new one splits keeps its lower part (the rest is forgotten, left to IsLost and
  // the RTO: never called lost on old information). New data starts at or past every
  // record's end and needs no scan.
  const bool beyond = xmit_count_ == 0 || !(begin < xmit_high_);
  for (unsigned i = 0; !beyond && i < xmit_count_;) {
    xmit_record& r = xmit_[i];
    if (!(begin < r.end) || !(r.begin < end)) {
      ++i; // apart
    } else if (r.begin < begin) {
      r.end = begin; // starts below: its lower part stays
      ++i;
    } else if (end < r.end) {
      r.begin = end; // ends above: its upper part stays
      ++i;
    } else { // inside: gone (trimmed, it would wrap round the sequence space)
      std::copy(xmit_ + i + 1, xmit_ + xmit_count_, xmit_ + i);
      --xmit_count_;
    }
  }
  if (xmit_count_ == max_xmit) {
    // Full: merge the two neighbours (in time and sequence) sent closest together, taking
    // the later time (which only delays a loss verdict); if none adjoin, the oldest goes.
    unsigned best = max_xmit;
    for (unsigned i = 0; i + 1 < xmit_count_; ++i)
      if (xmit_[i].end == xmit_[i + 1].begin && xmit_[i].retx() == xmit_[i + 1].retx() &&
          (best == max_xmit ||
           xmit_[i + 1].at() - xmit_[i].at() < xmit_[best + 1].at() - xmit_[best].at()))
        best = i;
    if (best == max_xmit) {
      best = 0;
    } else {
      xmit_[best].end = xmit_[best + 1].end;
      xmit_[best].stamp = std::max(xmit_[best].stamp, xmit_[best + 1].stamp);
      ++best;
    }
    std::copy(xmit_ + best + 1, xmit_ + xmit_count_, xmit_ + best);
    --xmit_count_;
  }
  if (xmit_count_ == 0 || xmit_high_ < end)
    xmit_high_ = end;
  xmit_[xmit_count_++] = {begin, end, at, retx};
}

void connection::rack_on_ack(const segment& s, seq old_una, time::instant now) noexcept {
  const seq a = s.acknowledgment;
  const seq fack_before = rack_fack_;
  const seq una = old_una < a ? a : old_una; // everything below is delivered
  // One pass: what each record still has out goes to `out`. A record may be delivered in
  // part: a burst the device cut into segments (all sent at the record's time) of which
  // some were SACKed. Its delivered pieces count as transmissions at that time ending
  // where they end (RFC 8985 orders those by end sequence), and what is left of it stays
  // out as records of the same time, so a hole inside a burst is "sent before" the
  // segments SACKed above it. (A record cut into more pieces than the log holds loses
  // its highest ones: left to IsLost and the RTO, never called lost on old information.)
  xmit_record out[max_xmit];
  unsigned kept = 0;
  for (unsigned i = 0; i < xmit_count_; ++i) {
    const xmit_record r = xmit_[i];
    const time::instant sent = r.at();
    const bool stale = !(old_una < r.end); // acknowledged before (not kept, normally)
    // The highest byte of the record this ACK delivers (r.begin: none), cumulatively or
    // in a SACK block, and what is left of it.
    seq hi = r.begin;
    if (!stale && old_una < a && r.begin < a)
      hi = a < r.end ? a : r.end;
    seq cur = r.begin < una ? una : r.begin;
    while (!stale && cur < r.end) {
      // A block holding `cur` delivers up to its end; else the remainder runs up to the
      // lowest block above `cur` (or the record's end).
      seq next = r.end;
      bool inside = false;
      for (unsigned b = 0; b < s.sack_count; ++b) {
        const auto& blk = s.sack[b];
        if (!(blk.begin < blk.end))
          continue;
        if (!(cur < blk.begin) && cur < blk.end) {
          inside = true;
          next = blk.end < r.end ? blk.end : r.end;
          break;
        }
        if (cur < blk.begin && blk.begin < next)
          next = blk.begin;
      }
      if (inside) {
        if (hi < next)
          hi = next;
      } else if (kept < max_xmit) {
        out[kept++] = {cur, next, sent, r.retx()};
      }
      cur = next;
    }
    if (stale || !(r.begin < hi))
      continue;
    {
      const time::duration rtt = now - sent;
      // RFC 8985 6.2 step 2: an ACK for a retransmission that came sooner than the least
      // RTT may be for the original; it says nothing about when the retransmission left.
      const bool ambiguous =
          r.retx() && (rack_min_rtt_ == time::duration::max() || rtt < rack_min_rtt_);
      if (!ambiguous) {
        if (rtt < rack_min_rtt_) // (a retransmission's, unambiguous, is never below it)
          rack_min_rtt_ = rtt;
        // Step 2: the most recently sent delivered transmission (by time, then sequence).
        if (sent > rack_xmit_ts_ || (sent == rack_xmit_ts_ && rack_end_seq_ < hi)) {
          rack_xmit_ts_ = sent;
          rack_end_seq_ = hi;
          rack_rtt_ = rtt;
        }
      }
      // Step 3: delivered below what an earlier ACK delivered, never resent: reordering.
      if (!r.retx() && hi < fack_before)
        rack_reordering_ = true;
      if (rack_fack_ < hi)
        rack_fack_ = hi;
    }
  }
  std::copy(out, out + kept, xmit_);
  xmit_count_ = static_cast<std::uint8_t>(kept);
}

void connection::rack_adapt(const segment& s, seq old_una) noexcept {
  // RFC 8985 6.2 step 4, and what step 3 cannot see: a segment that is late, but later than
  // the window allows, is resent before it arrives, and step 3 looks only at segments never
  // resent. The peer reports the second copy (a D-SACK, RFC 2883 4: a first block below the
  // ACK or inside the second). Both copies of what fast recovery resent arrived, so the
  // first was late and not lost: reordering, as in step 3 (decision 0234). A probe's copy
  // or one sent after a timeout says nothing of the kind: a timer sent it, not RACK.
  const seq a = s.acknowledgment;
  const seq una = old_una < a ? a : old_una;
  const bool round_over = una >= reo_round_end_;
  if (round_over)
    reo_round_end_ = una; // kept near SND.UNA: comparisons are modular
  bool late = false;
  if (s.sack_count > 0) {
    const auto& b = s.sack[0];
    const bool twice =
        b.end <= a || (s.sack_count > 1 && s.sack[1].begin <= b.begin && b.end <= s.sack[1].end);
    late = twice && b.begin < b.end && b.begin >= rxt_begin_ && b.end <= rxt_next_ &&
           b.end != tlp_end_;
  }
  if (late)
    rack_reordering_ = true;
  if (late && round_over) {
    // Once a round trip, and kept for 16 recoveries that see no more of it.
    reo_round_end_ = snd_max_;
    if (reo_mult_ < 255)
      ++reo_mult_;
    reo_persist_ = 16;
  } else if (old_una < recover_ && a >= recover_ && reo_persist_ > 0 && --reo_persist_ == 0) {
    reo_mult_ = 1;
  }
}

time::duration connection::rack_reo_wnd() const noexcept {
  // RFC 8985 6.2 step 4: no reordering window in recovery until reordering has been seen;
  // else a quarter of the least RTT, times what D-SACKs made of the multiplier, at most
  // SRTT. (Its other case, DupThresh segments SACKed, is IsLost at SND.UNA, which has
  // started recovery by then.)
  if (!rack_reordering_ && in_recovery_)
    return {};
  const time::duration base = rack_min_rtt_ == time::duration::max() ? srtt_ : rack_min_rtt_;
  return std::min(time::duration{base.ns * reo_mult_ / 4}, srtt_);
}

const connection::xmit_record* connection::rack_record(seq x) const noexcept {
  for (unsigned i = 0; i < xmit_count_; ++i)
    if (!(x < xmit_[i].begin) && x < xmit_[i].end)
      return &xmit_[i];
  return nullptr;
}

bool connection::rack_lost(seq x, time::instant now) const noexcept {
  if (rack_xmit_ts_ == time::instant::min())
    return false;
  // Step 5: sent before the latest delivered transmission, and outstanding for longer than
  // its RTT and the reordering window.
  const xmit_record* r = rack_record(x);
  return r != nullptr &&
         (r->at() < rack_xmit_ts_ || (r->at() == rack_xmit_ts_ && r->end < rack_end_seq_)) &&
         !(now < r->at() + rack_rtt_ + rack_reo_wnd());
}

void connection::rack_arm(time::instant now) noexcept {
  // The reordering timer (RFC 8985 6.2 step 5): when the first transmission sent before
  // RACK's would be lost. Those already lost are left to the ACK clock (a timer due now
  // would fire again at once).
  rack_deadline_ = time::instant::max();
  if (rack_xmit_ts_ == time::instant::min())
    return;
  const time::duration wait = rack_rtt_ + rack_reo_wnd();
  for (unsigned i = 0; i < xmit_count_; ++i) {
    const xmit_record& r = xmit_[i];
    const time::instant sent = r.at(), due = sent + wait;
    const bool before = sent < rack_xmit_ts_ || (sent == rack_xmit_ts_ && r.end < rack_end_seq_);
    if (before && now < due && due < rack_deadline_)
      rack_deadline_ = due;
  }
}

void connection::tlp_arm(time::instant now) noexcept {
  // RFC 8985 7.2: with data outstanding, out of recovery, no probe outstanding: two SRTTs
  // (one second before a sample), plus the worst delayed ACK when one segment is out, at
  // most until the RTO would expire (the probe then goes in its place, 7.3).
  // Loss recovery, fast or after a timeout, runs until SND.UNA passes `recover`; a FIN
  // alone outstanding is the RTO's; nothing in flight (or a closed window, which the
  // persist timer owns) stops the RTO and needs no probe.
  tlp_deadline_ = time::instant::max();
  if (!rack_on() || snd_una_ < recover_ || tlp_out_ || !(snd_una_ < data_end()) ||
      rto_deadline_ == time::instant::max())
    return;
  time::duration pto = have_rtt_ ? srtt_ * 2 : time::seconds(1);
  if (flight() <= mss_)
    pto += time::milliseconds(200);
  tlp_deadline_ = std::min(now + pto, rto_deadline_);
}
#endif

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
