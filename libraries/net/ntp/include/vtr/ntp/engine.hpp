// The full NTP client's protocol core (RFC 5905 9 to 13, decision 0056), sans-I/O: up to
// N associations, each with its own poll interval, reach register, outstanding request
// and clock filter; on every reply the fit associations go through selection,
// clustering and combining (select.hpp) and, when the system peer has a new sample, the
// combined offset disciplines the clock (discipline.hpp). The driver (full_client.hpp)
// moves the datagrams; a test or a simulation can drive this directly.
//
// Per association:
// - Requests carry a random transmit timestamp (the nonce a reply must echo, as in the
//   SNTP client) from `engine_config::seed`. One request is outstanding per association;
//   a new one replaces it, so a late reply to the old one is ignored.
// - The reach register (RFC 5905 13) shifts at every request and records each reply.
//   Three polls in a row without a reply shift an empty stage into the filter.
// - Polling starts with a burst (`burst` requests `burst_interval` apart, chrony's and
//   ntpd's iburst), then follows the system poll exponent between `min_poll` and
//   `max_poll`. A source that stops answering backs off: after `unreach_polls` polls
//   without a reply its exponent grows by one per further poll, up to `max_poll`. A RATE
//   kiss raises the source's floor by one; DENY and RSTR end the association (RFC 5905
//   7.4); another kiss is ignored. A server that says it is unsynchronized is unfit
//   until it says otherwise.
// - Loop detection: a server whose reference ID is ours (`own_reference_id`, the
//   composition's address) synchronizes to us and is unfit.
//
// The clock: stored offsets move with it. Before each reply is used, every filter is
// shifted by the discipline's frequency estimate over the time since the last event, and
// by each step, so offsets taken at different times are compared at one time.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>

#include <vtr/ntp/client.hpp>
#include <vtr/ntp/discipline.hpp>
#include <vtr/ntp/filter.hpp>
#include <vtr/ntp/packet.hpp>
#include <vtr/ntp/select.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/random/generator.hpp>

namespace vtr::ntp {

struct engine_config {
  // Keys the nonces (as client_config::seed). From the platform entropy source; no
  // default, so a composition that forgets it does not compile.
  random::key seed;
  discipline_config discipline{};
  int min_poll = 6;  // log2 s: 64 s (RFC 5905 MINPOLL is 4)
  int max_poll = 10; // log2 s: 1024 s (RFC 5905 MAXPOLL is 17)
  unsigned burst = 4;
  double burst_interval = 2.0; // s
  unsigned unreach_polls = 8;
  std::int8_t precision = -20;        // log2 s of the local clock's reading
  std::size_t min_sources = 1;        // RFC 5905 MINSANE: survivors needed to discipline
  std::uint32_t own_reference_id = 0; // 0: no loop check
  // Each source's bias (its asymmetry against the others) is learned once the
  // discipline's frequency standard deviation is below this.
  double bias_frequency_sigma = 1e-6;
  // The system poll grows only once the frequency standard deviation is below this.
  double poll_frequency_sigma = 1e-7;

  // Refuses a discipline that is not valid, polls outside 0 <= min_poll <= max_poll <=
  // max_poll_limit, a burst interval, a bias or a poll sigma that is not positive and
  // finite, and no unreach polls or sources. An engine with an invalid config adds no
  // association (`engine::add` returns nullopt), so it sends nothing.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return discipline.valid() && min_poll >= 0 && min_poll <= max_poll &&
           max_poll <= max_poll_limit && positive_finite(burst_interval) && unreach_polls > 0 &&
           min_sources > 0 && positive_finite(bias_frequency_sigma) &&
           positive_finite(poll_frequency_sigma);
  }
  static constexpr int max_poll_limit = 17; // RFC 5905 MAXPOLL, log2 s
};

struct association_stats {
  std::uint64_t sent = 0, accepted = 0, ignored = 0, kisses = 0, unsynchronized = 0;
  std::uint64_t misses = 0;
  std::uint64_t interleaved = 0; // replies used in interleaved mode
};

struct engine_stats {
  std::uint64_t replies = 0, ignored = 0, selections = 0, no_majority = 0;
  std::uint64_t clock_updates = 0, steps = 0, held = 0, refused = 0;
};

// What a reply did.
struct reply_outcome {
  verdict::kind what = verdict::ignore;
  std::optional<adjustment> adjust; // apply it to the clock now
};

// `Interleaved`: client-server interleaved mode (RFC 9769 2, chrony's xleave). After a
// valid reply, a request's origin is the server's receive timestamp of that reply and
// its receive and transmit fields are two random nonces. A reply echoing the transmit
// nonce is basic; one echoing the receive nonce is interleaved: its transmit timestamp
// is when the server's previous reply actually left, and the offset and delay are those
// of the previous exchange (RFC 9769's first set: T1 our previous transmit, T2 the
// server's previous receive, T3 that reply's transmit, T4 our receive of it), moved to
// now with the clock. Our transmit times are taken after each send (`transmitted`). A
// kiss or invalid reply keeps the state, four polls without a reply or a step of the
// clock drop it (the next request is basic). A server that never answers interleaved is
// used in basic mode. Without it an association has no such fields.
template <std::size_t N, bool Interleaved = false>
class engine {
  static_assert(N >= 1 && N <= 64, "engine: 1 to 64 associations");

public:
  explicit constexpr engine(const engine_config& c) noexcept
      : cfg_(c), rng_(c.seed), discipline_(c.discipline), poll_(c.min_poll) {}

  // A new association, polled at once (with a burst). nullopt when all N are in use, or
  // when the config is not valid (`engine_config::valid`).
  constexpr std::optional<std::size_t> add() noexcept {
    if (!cfg_.valid())
      return std::nullopt;
    for (std::size_t i = 0; i < N; ++i)
      if (!a_[i].used) {
        a_[i] = association{};
        a_[i].used = true;
        a_[i].burst_left = cfg_.burst;
        a_[i].poll = cfg_.min_poll;
        a_[i].floor = cfg_.min_poll;
        return i;
      }
    return std::nullopt;
  }
  constexpr void remove(std::size_t i) noexcept { a_[i] = association{}; }

  // The request association i sends now, the local clock reading `t1`; a previous one
  // still unanswered is a miss. nullopt: none (the association is unused or refused, or
  // our clock has no UTC).
  constexpr std::optional<packet> request(std::size_t i, instant t1,
                                          const leap_table& leaps) noexcept {
    association& a = a_[i];
    if (!a.used || a.refused || !leaps.to_utc(t1))
      return std::nullopt;
    a.reach = static_cast<std::uint8_t>(a.reach << 1);
    if (a.outstanding) {
      ++a.stats.misses;
      if ((a.reach & 0x7) == 0) {
        advance(t1);
        a.filter.miss(t1);
      }
      if (a.reach == 0 && a.burst_left == 0 && ++a.unreach >= cfg_.unreach_polls &&
          a.poll < cfg_.max_poll)
        ++a.poll;
    }
    if (a.burst_left > 0)
      --a.burst_left;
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
    ++a.stats.sent;
    return rq;
  }

  // The request association i sent last left at `when` (read after the send completed,
  // or a driver timestamp): its T1.
  constexpr void transmitted(std::size_t i, instant when) noexcept {
    if (a_[i].outstanding)
      a_[i].t1 = when;
  }

  // Seconds until association i's next request.
  [[nodiscard]] constexpr double interval(std::size_t i) const noexcept {
    const association& a = a_[i];
    if (a.burst_left > 0)
      return cfg_.burst_interval;
    int p = poll_ > a.poll ? poll_ : a.poll;
    p = p < a.floor ? a.floor : p;
    p = p > cfg_.max_poll ? cfg_.max_poll : p;
    return exp2_seconds(p);
  }

  // A reply from association i's server, received at local time t4.
  constexpr reply_outcome reply(std::size_t i, const packet& p, instant t4,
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
    if (v.what == verdict::kiss) {
      ++a.stats.kisses;
      if (v.kiss_code == rate_code) {
        a.burst_left = 0;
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

  // The composition's address as a reference ID, set after the engine is made.
  constexpr void set_own_reference_id(std::uint32_t id) noexcept { cfg_.own_reference_id = id; }

  // State for a server built on this clock (RFC 5905's system variables): synchronized
  // once the discipline has an update and a system peer, stratum one more than the
  // peer's, the root delay and dispersion through it, its reference ID as given by
  // set_reference_id (the driver gives the peer's IPv4 address).
  [[nodiscard]] constexpr server_status status(instant now) const noexcept {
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
  constexpr void set_reference_id(std::size_t i, std::uint32_t id) noexcept { a_[i].peer_id = id; }

  [[nodiscard]] constexpr const clock_discipline& discipline() const noexcept {
    return discipline_;
  }
  [[nodiscard]] constexpr const engine_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] constexpr int poll() const noexcept { return poll_; }
  [[nodiscard]] constexpr bool has_system_peer() const noexcept { return have_peer_; }
  [[nodiscard]] constexpr std::size_t system_peer() const noexcept { return sys_peer_; }
  [[nodiscard]] constexpr double system_offset() const noexcept { return sys_offset_; }
  [[nodiscard]] constexpr double system_jitter() const noexcept { return sys_jitter_; }
  [[nodiscard]] constexpr std::uint8_t leap() const noexcept {
    return have_peer_ ? a_[sys_peer_].leap : std::uint8_t{3};
  }

  // Per-association views.
  [[nodiscard]] constexpr bool used(std::size_t i) const noexcept { return a_[i].used; }
  [[nodiscard]] constexpr bool refused(std::size_t i) const noexcept { return a_[i].refused; }
  [[nodiscard]] constexpr std::uint8_t reach(std::size_t i) const noexcept { return a_[i].reach; }
  [[nodiscard]] constexpr candidate::verdict verdict_of(std::size_t i) const noexcept {
    return a_[i].verdict;
  }
  [[nodiscard]] constexpr const clock_filter& filter(std::size_t i) const noexcept {
    return a_[i].filter;
  }
  [[nodiscard]] constexpr const association_stats& stats(std::size_t i) const noexcept {
    return a_[i].stats;
  }
  [[nodiscard]] constexpr bool outstanding(std::size_t i, timestamp origin) const noexcept {
    if (!a_[i].used || !a_[i].outstanding)
      return false;
    if constexpr (Interleaved)
      if (!a_[i].x.rx_nonce.zero() && a_[i].x.rx_nonce == origin)
        return true;
    return a_[i].nonce == origin;
  }
  // The root distance of association i at `now` (RFC 5905 A.5.5.2).
  [[nodiscard]] constexpr double root_distance(std::size_t i, instant now) const noexcept {
    const association& a = a_[i];
    const double d = a.root_delay + a.filter.delay();
    return (d > mindisp ? d : mindisp) / 2 + a.root_dispersion + a.filter.dispersion(now) +
           a.filter.jitter();
  }

private:
  struct xleave_state {
    bool have_prev = false;
    timestamp prev_rx{}, rx_nonce{};
    instant prev_t1{}, prev_t4{};
  };
  struct no_xleave {};
  struct association {
    bool used = false, refused = false, outstanding = false, synchronized = false;
    std::uint8_t reach = 0;
    unsigned burst_left = 0, unreach = 0;
    int poll = 6, floor = 6;
    timestamp nonce{};
    instant t1{};
    std::uint8_t stratum = 0, leap = 0;
    std::uint32_t reference_id = 0, peer_id = 0;
    double root_delay = 0.0, root_dispersion = 0.0;
    double bias = 0.0; // its samples' mean departure from the discipline (s)
    std::uint64_t bias_n = 0;
    clock_filter filter{};
    candidate::verdict verdict = candidate::verdict::falseticker;
    association_stats stats{};
    [[no_unique_address]] std::conditional_t<Interleaved, xleave_state, no_xleave> x{};
  };

  // Moves every stored offset to `now` with the clock's estimated frequency error.
  constexpr void advance(instant now) noexcept {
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

  [[nodiscard]] constexpr bool fit(const association& a, instant now) const noexcept {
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

  // Selection after association `from` got the sample `o`.
  constexpr std::optional<adjustment> clock_select(instant now, std::size_t from,
                                                   const observation& o, bool took) noexcept {
    std::array<candidate, N> c{};
    std::array<std::size_t, N> owner{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < N; ++i) {
      a_[i].verdict = candidate::verdict::falseticker;
      if (!fit(a_[i], now))
        continue;
      c[n] = {a_[i].filter.offset(), a_[i].filter.jitter(), root_distance(i, now), a_[i].stratum};
      owner[n++] = i;
    }
    ++stats_.selections;
    const selection s = select_sources<N>(std::span<candidate>(c.data(), n));
    for (std::size_t k = 0; k < n; ++k)
      a_[owner[k]].verdict = c[k].result;
    if (!s.ok || s.survivors < cfg_.min_sources) {
      ++stats_.no_majority;
      return std::nullopt;
    }
    const std::size_t peer = owner[s.system_peer];
    have_peer_ = true;
    sys_peer_ = peer;
    sys_offset_ = s.offset;
    sys_jitter_ = s.jitter;
    // Every new sample of a surviving source updates the discipline once (decision 0056),
    // less its source's bias relative to the survivors: each source's path asymmetry
    // offsets all its samples alike, so switching between sources would otherwise feed
    // the spread of the asymmetries to the clock as noise. A source's bias is the slow
    // average (1/n, then 1/32) of its filter choice's departure from the combined
    // offset; the combine's own bias (the survivors' asymmetries weighted by 1 / root
    // distance) is the part no client can see and stays in. The slow average also
    // keeps out the combined offset's wobble as the weights move with each source's
    // dispersion (a lost reply ages one source's weight against the others'). The variance of a
    // sample: a delay exceeding the filter's least by e puts its offset within e / 2 (the
    // queueing went one way or the other), taken as uniform (e^2 / 12), plus a quarter
    // of the source's jitter squared for the error of the least-delay sample itself. A
    // large combined offset is acted on as one (a step).
    association& src = a_[from];
    if (!took || (src.verdict != candidate::verdict::survivor &&
                  src.verdict != candidate::verdict::system_peer))
      return std::nullopt;
    const double prec = exp2_seconds(cfg_.precision);
    const double excess = o.delay > src.filter.delay() ? o.delay - src.filter.delay() : 0.0;
    double r = excess * excess / 12 + src.filter.jitter() * src.filter.jitter() / 4 + prec * prec;
    // While the source's filter holds fewer than four samples its least delay means
    // little: at least the bound every exchange obeys (RFC 4330 5: within half the delay).
    if (src.filter.valid_samples() < 4) {
      const double half = o.delay / 2;
      r = r < half * half ? half * half : r;
    }
    const double step_at = discipline_.config().step_threshold;
    const bool large = s.offset > step_at || s.offset < -step_at;
    double z = s.offset;
    if (large) {
      // The combined offset is made of filter choices up to a burst old, on a clock whose
      // frequency is not yet known: after the step the time error is uncertain by the
      // frequency's uncertainty over that age. Without it the next sample's departure
      // reads as frequency (in the twin at poll 1: 90 ppm for a 30 ppm clock, 40 s to
      // settle).
      const double fsig = discipline_.started() ? discipline_.frequency_sigma()
                                                : discipline_.config().initial_frequency_sigma;
      double age = 0.0;
      for (std::size_t k = 0; k < N; ++k)
        if (a_[k].used && (a_[k].verdict == candidate::verdict::survivor ||
                           a_[k].verdict == candidate::verdict::system_peer)) {
          const double ak = to_seconds(now - a_[k].filter.time());
          age = ak > age ? ak : age;
        }
      r += fsig * fsig * age * age;
    } else {
      // The departure is measured against the combined offset of the moment (every
      // filter is kept current by the frequency correction), not against the clock's
      // prediction: the clock's own wander is common to both and cancels. But only once
      // the frequency is known (to `bias_frequency_sigma`): before, the filters are moved
      // with a frequency that is still wrong, their choices of different ages disagree by
      // that error times their age, and the 1/n average kept those first departures as
      // bias for hundreds of samples. Their slow decay fed the discipline a drifting
      // offset that it took for frequency, 2.5 ppm off at 3 sigma under 30% loss (review
      // P13T-1: B6 then failed on 7 of 12 seeds, B3 with a liar on one).
      if (src.filter.has_output() && discipline_.started() &&
          discipline_.frequency_sigma() < cfg_.bias_frequency_sigma) {
        const double e = src.filter.offset() - s.offset;
        ++src.bias_n;
        const double alpha = src.bias_n < 32 ? 1.0 / static_cast<double>(src.bias_n) : 1.0 / 32;
        src.bias += alpha * (e - src.bias);
      }
      z = o.offset - src.bias;
    }
    const adjustment adj = discipline_.update(now, z, r, exp2_seconds(poll_));
    switch (adj.what) {
    case adjustment::kind::stepped:
      ++stats_.steps;
      for (auto& a : a_)
        if (a.used) {
          a.filter.shift(-adj.step);
          // A request in flight was stamped on the old time: its reply, arriving on the
          // new, would measure half the step (the sources polled together, as the burst
          // does, would step the clock back and forth).
          if (a.outstanding)
            a.t1 = a.t1 + from_seconds(adj.step);
          if constexpr (Interleaved)
            a.x.have_prev = false; // its timestamps are on the old time
        }
      updated_ = now;
      ++stats_.clock_updates;
      break;
    case adjustment::kind::slewed:
      ++stats_.clock_updates;
      updated_ = now;
      // The poll rule compares the residual with the system peer's own jitter: the
      // asymmetry spread in the system jitter is a bias, not noise to poll for.
      poll_adjust(discipline_.time_error(), a_[peer].filter.jitter());
      break;
    case adjustment::kind::held:
      ++stats_.held;
      break;
    case adjustment::kind::refused:
      ++stats_.refused;
      break;
    }
    return adj;
  }

  // RFC 5905 A.5.5.6 (clock_adjust's poll rule): a residual within PGATE jitters counts
  // towards a longer poll, a larger one twice as fast towards a shorter.
  constexpr void poll_adjust(double offset, double jitter) noexcept {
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

  engine_config cfg_;
  random::generator rng_;
  clock_discipline discipline_;
  std::array<association, N> a_{};
  engine_stats stats_{};
  int poll_;
  int count_ = 0;
  bool have_event_ = false, have_peer_ = false;
  instant event_{}, updated_{};
  std::size_t sys_peer_ = 0;
  double sys_offset_ = 0.0, sys_jitter_ = 0.0;
};

} // namespace vtr::ntp
