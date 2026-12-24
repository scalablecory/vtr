// The bodies of ntp::engine's member functions (vtr/ntp/engine.hpp, which declares them
// with their contracts), but for clock_select (detail/engine_select.hpp). Part of
// engine.hpp, which includes it after the class; included first, it includes engine.hpp,
// which then finishes this file's definitions.
#pragma once

#include <vtr/ntp/engine.hpp> // IWYU pragma: keep

namespace vtr::ntp {

template <std::size_t N, bool Interleaved>
constexpr std::optional<std::size_t> engine<N, Interleaved>::add() noexcept {
  if (!cfg_.valid())
    return std::nullopt;
  for (std::size_t i = 0; i < N; ++i)
    if (!a_[i].used) {
      a_[i] = association{};
      a_[i].used = true;
      a_[i].burst_left = cfg_.burst;
      a_[i].burst_extra = cfg_.burst > 0 ? cfg_.burst_extra : 0;
      a_[i].poll = cfg_.min_poll;
      a_[i].floor = cfg_.min_poll;
      return i;
    }
  return std::nullopt;
}

template <std::size_t N, bool Interleaved>
constexpr std::optional<packet> engine<N, Interleaved>::request(std::size_t i, instant t1,
                                                                const leap_table& leaps) noexcept {
  association& a = a_[i];
  if (!a.used || a.refused || !leaps.to_utc(t1))
    return std::nullopt;
  a.asked_in_burst = in_burst(a);
  if (a.asked_in_burst) {
    end_burst(a);
    if (!in_burst(a)) // only making up for lost ones, and another source set the clock
      return std::nullopt;
  }
  a.reach = static_cast<std::uint8_t>(a.reach << 1);
  if (a.outstanding) {
    ++a.stats.misses;
    if (a.burst_extra > 0) {
      --a.burst_extra;
      ++a.burst_lost;
    }
    if ((a.reach & 0x7) == 0) {
      advance(t1);
      a.filter.miss(t1);
    }
    if (a.reach == 0 && !in_burst(a) && ++a.unreach >= cfg_.unreach_polls && a.poll < cfg_.max_poll)
      ++a.poll;
    // The system peer's reach register emptied (RFC 5905 13: unreachable, which fit()
    // refuses): no system peer, so the clock is unsynchronized, until a selection finds
    // one among the sources still answering.
    if (a.reach == 0 && have_peer_ && sys_peer_ == i)
      have_peer_ = false;
  }
  if (a.burst_left > 0)
    --a.burst_left;
  else if (a.burst_lost > 0)
    --a.burst_lost;
  packet rq;
  rq.version = 4;
  rq.mode = static_cast<std::uint8_t>(mode::client);
  rq.poll = static_cast<std::int8_t>(a.poll);
  rq.precision = cfg_.precision;
  a.nonce = timestamp::from_raw(rng_.next() | 1);
  rq.transmit = a.nonce;
  if constexpr (Interleaved) {
    // Four polls unanswered: start again in basic mode. After the shift above, bit 0 is
    // this request's and bits 1 to 4 the last four's.
    if ((a.reach & 0x1f) == 0 && a.outstanding)
      a.x.have_prev = false;
    if (a.x.have_prev) {
      rq.origin = a.x.prev_rx;
      do
        a.x.rx_nonce = timestamp::from_raw(rng_.next() | 1);
      while (a.x.rx_nonce == a.nonce);
      rq.receive = a.x.rx_nonce;
    } else {
      a.x.rx_nonce = {};
    }
  }
  a.t1 = t1;
  a.outstanding = true;
  end_burst(a);
  ++a.stats.sent;
  return rq;
}

template <std::size_t N, bool Interleaved>
constexpr double engine<N, Interleaved>::interval(std::size_t i) const noexcept {
  const association& a = a_[i];
  if (in_burst(a))
    return cfg_.burst_interval;
  int p = poll_ > a.poll ? poll_ : a.poll;
  p = p < a.floor ? a.floor : p;
  p = p > cfg_.max_poll ? cfg_.max_poll : p;
  return exp2_seconds(p);
}

template <std::size_t N, bool Interleaved>
constexpr reply_outcome engine<N, Interleaved>::reply(std::size_t i, const packet& p, instant t4,
                                                      const leap_table& leaps) noexcept {
  reply_outcome out;
  association& a = a_[i];
  if (!a.used || !a.outstanding) {
    ++stats_.ignored;
    return out;
  }
  bool interleaved = false;
  verdict v;
  if constexpr (Interleaved) {
    if (a.x.have_prev && !a.x.rx_nonce.zero() && p.origin == a.x.rx_nonce) {
      // The previous exchange: T2 is the server's receive time of our previous
      // request, T3 the transmit time of its reply to it.
      packet q = p;
      q.receive = a.x.prev_rx;
      v = judge_reply(q, a.x.rx_nonce, a.x.prev_t1, a.x.prev_t4, leaps);
      interleaved = true;
    }
  }
  if (!interleaved)
    v = judge_reply(p, a.nonce, a.t1, t4, leaps);
  out.what = v.what;
  if (v.what == verdict::ignore) {
    ++a.stats.ignored;
    ++stats_.ignored;
    return out;
  }
  a.outstanding = false; // a duplicate of this reply is ignored
  const bool was_in_burst = in_burst(a);
  end_burst(a);
  out.reschedule = was_in_burst && !in_burst(a);
  if (v.what == verdict::kiss) {
    ++a.stats.kisses;
    if (v.kiss_code == rate_code) {
      a.burst_left = 0;
      a.burst_lost = a.burst_extra = 0;
      out.reschedule = true;
      a.floor = a.floor + 1 > cfg_.max_poll ? cfg_.max_poll : a.floor + 1;
      if (a.poll < a.floor)
        a.poll = a.floor;
    } else if (v.kiss_code == deny_code || v.kiss_code == rstr_code) {
      a.refused = true;
    }
    return out;
  }
  if (v.what == verdict::unsynchronized) {
    ++a.stats.unsynchronized;
    a.synchronized = false;
    return out;
  }
  ++stats_.replies;
  ++a.stats.accepted;
  // A poll answered with fewer than `burst` replies in the reach register, and no system
  // peer: another burst (RFC 5905 13.2) for those it lacks, this reply counted, or the
  // filter would take a poll for each to be fit. Not on the answer to a burst's own
  // request: two bursts would share a poll interval. Never at a server that has asked for
  // fewer requests (its floor is raised).
  const auto answered = static_cast<unsigned>(std::popcount(a.reach)) + 1;
  if (answered < cfg_.burst && !a.asked_in_burst && !have_peer_ && a.floor == cfg_.min_poll) {
    a.burst_left = cfg_.burst - answered;
    a.burst_extra = cfg_.burst_extra;
    out.reschedule = true;
  }
  a.reach |= 1;
  a.unreach = 0;
  a.synchronized = true;
  a.stratum = p.stratum;
  a.leap = p.leap;
  a.reference_id = p.reference_id;
  a.root_delay = to_seconds(from_short(p.root_delay));
  a.root_dispersion = to_seconds(from_short(p.root_dispersion));
  if (a.poll > cfg_.min_poll && a.burst_left == 0 && a.poll > poll_)
    a.poll = poll_ > a.floor ? poll_ : a.floor; // answering again: back to the system poll
  advance(t4);
  const double local_precision = exp2_seconds(cfg_.precision);
  observation o;
  o.offset = to_seconds(v.s.offset);
  o.delay = to_seconds(v.s.delay);
  o.dispersion = exp2_seconds(p.precision) + local_precision + phi * to_seconds(t4 - a.t1);
  if constexpr (Interleaved) {
    if (interleaved) {
      // Measured at our previous receive: moved to now as the filters are.
      const double age = to_seconds(t4 - a.x.prev_t4);
      if (discipline_.started())
        o.offset -= discipline_.frequency_error() * age;
      o.dispersion += phi * age;
      ++a.stats.interleaved;
    }
    a.x.prev_rx = p.receive;
    a.x.prev_t1 = a.t1;
    a.x.prev_t4 = t4;
    a.x.have_prev = true;
  }
  o.time = t4;
  a.filter.set_poll_hint(interval(i));
  // The spike gate allows for what the clock's frequency uncertainty moves it by since
  // the last choice (before the frequency is known, a drifting clock is not a spike).
  const double since = a.filter.has_output() ? to_seconds(t4 - a.filter.time()) : 0.0;
  const double fsig = discipline_.started() ? discipline_.frequency_sigma()
                                            : cfg_.discipline.initial_frequency_sigma;
  const auto spikes = a.filter.spikes();
  (void)a.filter.add(o, local_precision, 3 * fsig * since);
  // A sample the filter did not take (held back by the popcorn suppressor, or stored
  // as invalid: a dispersion of MAXDISP or more) selects but does not reach the
  // discipline (review P13T-4).
  const bool took = a.filter.spikes() == spikes && o.dispersion < maxdisp;
  out.adjust = clock_select(t4, i, o, took);
  return out;
}

template <std::size_t N, bool Interleaved>
constexpr server_status engine<N, Interleaved>::status(instant now) const noexcept {
  server_status s;
  if (!have_peer_ || discipline_.updates() == 0)
    return s;
  const association& a = a_[sys_peer_];
  s.synchronized = true;
  s.stratum = static_cast<std::uint8_t>(a.stratum + 1 > 15 ? 15 : a.stratum + 1);
  s.precision = cfg_.precision;
  s.root_delay = from_seconds(a.root_delay + a.filter.delay());
  s.root_dispersion =
      from_seconds(a.root_dispersion + a.filter.dispersion(now) + sys_jitter_ +
                   phi * to_seconds(now - updated_) + fmath::fabs(discipline_.time_error()));
  s.reference_id = a.peer_id;
  s.reference = updated_;
  return s;
}

template <std::size_t N, bool Interleaved>
constexpr bool engine<N, Interleaved>::outstanding(std::size_t i, timestamp origin) const noexcept {
  if (!a_[i].used || !a_[i].outstanding)
    return false;
  if constexpr (Interleaved)
    if (!a_[i].x.rx_nonce.zero() && a_[i].x.rx_nonce == origin)
      return true;
  return a_[i].nonce == origin;
}

template <std::size_t N, bool Interleaved>
constexpr double engine<N, Interleaved>::root_distance(std::size_t i, instant now) const noexcept {
  const association& a = a_[i];
  const double d = a.root_delay + a.filter.delay();
  return (d > mindisp ? d : mindisp) / 2 + a.root_dispersion + a.filter.dispersion(now) +
         a.filter.jitter();
}

template <std::size_t N, bool Interleaved>
constexpr source_state engine<N, Interleaved>::state_of(std::size_t association_index,
                                                        instant now) const noexcept {
  const association& a = a_[association_index];
  if (!a.used)
    return source_state::unused;
  if (a.refused)
    return source_state::refused;
  // Its last reply said unsynchronized (leap 3 or stratum 16): answering, unfit.
  if (!a.synchronized && a.stats.unsynchronized > 0)
    return source_state::unfit;
  if (a.reach == 0)
    return a.unreach >= cfg_.unreach_polls ? source_state::unreachable : source_state::pending;
  if (!a.filter.has_output())
    return source_state::pending;
  if (!fit(a, now))
    return source_state::unfit;
  switch (a.verdict) {
  case candidate::verdict::system_peer:
    return source_state::selected;
  case candidate::verdict::survivor:
    return source_state::combined;
  case candidate::verdict::outlier:
    return source_state::outlier;
  case candidate::verdict::falseticker:
    break;
  }
  return source_state::falseticker;
}

template <std::size_t N, bool Interleaved>
constexpr source_snapshot engine<N, Interleaved>::source(std::size_t association_index,
                                                         instant now) const noexcept {
  const association& a = a_[association_index];
  source_snapshot s;
  s.state = state_of(association_index, now);
  if (!a.used)
    return s;
  s.reach = a.reach;
  s.stratum = a.stratum;
  s.leap = a.leap;
  s.poll = static_cast<std::int8_t>(a.burst_left > 0 ? cfg_.min_poll
                                                     : (poll_ > a.poll ? poll_ : a.poll));
  if (s.poll < a.floor)
    s.poll = static_cast<std::int8_t>(a.floor);
  if (s.poll > cfg_.max_poll)
    s.poll = static_cast<std::int8_t>(cfg_.max_poll);
  s.has_sample = a.filter.has_output();
  if (s.has_sample) {
    s.offset = a.filter.offset();
    s.delay = a.filter.delay();
    s.dispersion = a.filter.dispersion(now);
    s.jitter = a.filter.jitter();
  }
  s.root_delay = a.root_delay;
  s.root_dispersion = a.root_dispersion;
  s.sent = a.stats.sent;
  s.accepted = a.stats.accepted;
  s.kisses = a.stats.kisses;
  return s;
}

template <std::size_t N, bool Interleaved>
constexpr system_snapshot engine<N, Interleaved>::system(instant now) const noexcept {
  system_snapshot s;
  const server_status st = status(now);
  s.synchronized = st.synchronized;
  s.poll = static_cast<std::int8_t>(poll_);
  s.offset = sys_offset_;
  s.jitter = sys_jitter_;
  s.frequency = discipline_.frequency();
  s.steps = discipline_.steps();
  s.updates = discipline_.updates();
  for (const association& a : a_)
    s.sources += a.used ? 1 : 0;
  if (have_peer_)
    s.system_peer = sys_peer_;
  if (discipline_.updates() > 0)
    s.since_update = to_seconds(now - updated_);
  if (st.synchronized) {
    s.stratum = st.stratum;
    s.leap = leap();
    s.root_delay = to_seconds(st.root_delay);
    s.root_dispersion = to_seconds(st.root_dispersion);
  }
  return s;
}

template <std::size_t N, bool Interleaved>
constexpr void engine<N, Interleaved>::advance(instant now) noexcept {
  if (have_event_ && discipline_.started()) {
    const double dt = to_seconds(now - event_);
    if (dt > 0) {
      const double d = -discipline_.frequency_error() * dt;
      for (auto& a : a_)
        if (a.used)
          a.filter.shift(d);
    }
  }
  if (!have_event_ || event_ < now)
    event_ = now;
  have_event_ = true;
}

template <std::size_t N, bool Interleaved>
constexpr bool engine<N, Interleaved>::fit(const association& a, instant now) const noexcept {
  if (!a.used || a.refused || !a.synchronized || a.reach == 0 || !a.filter.has_output())
    return false;
  if (a.stratum >= 16 || a.leap == 3)
    return false;
  if (cfg_.own_reference_id != 0 && a.reference_id == cfg_.own_reference_id)
    return false;
  const double d = a.root_delay + a.filter.delay();
  const double lambda = (d > mindisp ? d : mindisp) / 2 + a.root_dispersion +
                        a.filter.dispersion(now) + a.filter.jitter();
  return lambda < maxdist + phi * exp2_seconds(poll_);
}

template <std::size_t N, bool Interleaved>
constexpr void engine<N, Interleaved>::poll_adjust(double offset, double jitter) noexcept {
  constexpr int limit = 30;
  constexpr double pgate = 4.0;
  // The model predicting the time error over this poll worse than half the jitter (the
  // oscillator wanders faster than assumed when the poll grew): shorter at once.
  if (poll_ > cfg_.min_poll && discipline_.phase_sigma_after(exp2_seconds(poll_)) > jitter / 4) {
    count_ = 0;
    --poll_;
    return;
  }
  if (fmath::fabs(offset) < pgate * jitter) {
    count_ += poll_;
    if (count_ > limit) {
      count_ = limit;
      // And (decision 0056) only while the clock model predicts the time error over
      // the longer poll to a quarter of the jitter: the oscillator's noise and the
      // frequency's uncertainty, not only the residual, set how long it may go
      // unmeasured.
      const double grow = discipline_.phase_sigma_after(exp2_seconds(poll_ + 1));
      // And (review P13T-1) only once the frequency is known to poll_frequency_sigma:
      // while it converges, the filters hold samples moved with a frequency still
      // wrong, the peer jitter grows with that error, and the comparison above passed
      // with the frequency 2 ppm uncertain (and 2.7 ppm off): 256 s polls at 1050 s
      // under 30% loss, then 2 ms of time error.
      if (poll_ < cfg_.max_poll && grow < jitter / 8 &&
          discipline_.frequency_sigma() < cfg_.poll_frequency_sigma) {
        count_ = 0;
        ++poll_;
      }
    }
  } else {
    count_ -= 2 * poll_;
    if (count_ < -limit) {
      count_ = -limit;
      if (poll_ > cfg_.min_poll) {
        count_ = 0;
        --poll_;
      }
    }
  }
}

} // namespace vtr::ntp
