// The full NTP client's simulated twin (decision 0056): a local oscillator from clocksim
// whose reading the engine disciplines, and servers over paths with a fixed delay each
// way (so an asymmetry), exponential queueing, loss, a server that lies by a constant
// and one that steps. Event-driven in true time (double seconds from the start); the
// engine sees only packets and its own clock's readings, as over a network.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include <vtr/clocksim/clocksim.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/ntp/engine.hpp>

namespace twin {

using namespace vtr;

struct path {
  double forward = 0.010, back = 0.010; // fixed one-way delays, s
  double queue = 0.0002;                // mean exponential queueing per direction, s
  double loss = 0.0;                    // per direction
  // A loaded client reads its clock late after this share of the replies: by a mean of
  // `late` (exponential), s.
  double late_share = 0.0, late = 0.0;
};

struct server_model {
  path p{};
  double bias = 0.0;                  // the server's time minus true time, s (a liar's error)
  double step_at = -1, step_by = 0.0; // from true time step_at on, bias += step_by
  std::uint8_t stratum = 1;
  double root_delay = 0.0, root_dispersion = 0.0002;
  std::uint32_t reference_id = ntp::code("GPS\0");
  double silent_from = -1, silent_to = -1; // no replies in [from, to)
  std::vector<unsigned> lose{};            // the requests lost (0: the first sent)
  unsigned answer_every = 1;               // only every Nth request is answered
  std::uint32_t kiss = 0;                  // answers only with this kiss-o'-death,
  double kiss_until = 1e300;               // until then
  double synchronized_from = 0.0;          // says it is unsynchronized before
};

struct config {
  clocksim::oscillator_params osc{
      .y0 = 4e-5, .drift = 0.0, .noise = {.r = 0, .q1 = 1e-18, .q2 = 1e-17, .q3 = 0}};
  double initial_offset = 0.5; // the local clock minus true time at the start, s
  std::uint64_t seed = 1;
  ntp::engine_config engine{.seed = random::key{0x1234, 0x5678}};
};

// One point of the record: true time, the disciplined clock's time error and its
// fractional frequency error.
struct point {
  double t, te, y;
};

template <std::size_t N>
class world {
public:
  world(const config& c, const std::vector<server_model>& servers)
      : cfg_(c), osc_(c.osc, c.seed), rng_(c.seed * 7919 + 1), eng_(c.engine), servers_(servers),
        base_(*leaps_.to_tai({vtr::timebase::days_from_civil(2026, 12, 11) * 86400, 0, false})) {
    for (std::size_t i = 0; i < servers_.size(); ++i) {
      auto id = eng_.add();
      VTR_ASSERT(id.has_value());
      ids_.push_back(*id);
      eng_.set_reference_id(*id, 0x0a000001u + static_cast<std::uint32_t>(i));
      next_send_.push_back(0.1 * static_cast<double>(i));
    }
  }

  // Runs to true time `until`, recording a point every `every` seconds.
  void run(double until, double every = 16.0) {
    while (t_ < until) {
      // The next event: a send, a reply's arrival or a record point.
      double next = next_record_;
      int kind = 0;
      std::size_t which = 0;
      for (std::size_t i = 0; i < next_send_.size(); ++i)
        if (next_send_[i] < next) {
          next = next_send_[i];
          kind = 1;
          which = i;
        }
      for (std::size_t k = 0; k < flight_.size(); ++k)
        if (flight_[k].arrive < next) {
          next = flight_[k].arrive;
          kind = 2;
          which = k;
        }
      if (next > until)
        next = until;
      advance(next);
      if (kind == 0 || next == until) {
        if (t_ >= next_record_) {
          record_.push_back({t_, time_error(), frequency_error()});
          next_record_ += every;
        }
        continue;
      }
      if (kind == 1)
        send(which);
      else
        arrive(which);
    }
  }

  [[nodiscard]] double time_error() const { return osc_.phase() + steer_ + cfg_.initial_offset; }
  [[nodiscard]] double frequency_error() const { return osc_.frequency() + freq_; }
  [[nodiscard]] const std::vector<point>& record() const { return record_; }
  [[nodiscard]] const ntp::engine<N>& engine() const { return eng_; }
  [[nodiscard]] std::size_t id(std::size_t server) const { return ids_[server]; }
  [[nodiscard]] unsigned steps() const { return steps_; }
  [[nodiscard]] double first_step_at() const { return first_step_; }
  // How often each server was the system peer or a survivor, sampled at each update from
  // true time `count_from` on.
  [[nodiscard]] std::uint64_t chosen(std::size_t server) const {
    return server < chosen_.size() ? chosen_[server] : 0;
  }
  // The same, counting only the updates where its filter's choice carries its error
  // (a liar's bias or a stepper's step): an older, good choice is not counted.
  [[nodiscard]] std::uint64_t chosen_wrong(std::size_t server) const {
    return server < chosen_wrong_.size() ? chosen_wrong_[server] : 0;
  }
  void count_from(double t) { count_from_ = t; }

private:
  struct flight {
    std::size_t server;
    double arrive;
    ntp::packet reply;
  };

  // Advances the oscillator and the steering to true time t.
  void advance(double t) {
    const double dt = t - t_;
    if (dt > 0) {
      osc_.step(dt);
      steer_ += freq_ * dt;
      t_ = t;
    }
  }
  [[nodiscard]] ntp::instant local_now() const {
    return base_ + ntp::from_seconds(t_ + time_error());
  }
  double exponential(double mean) { return -mean * fmath::log(1.0 - rng_.uniform()); }
  bool lost(double p) { return p > 0 && rng_.uniform() < p; }

  void send(std::size_t s) {
    const std::size_t i = ids_[s];
    const auto rq = eng_.request(i, local_now(), leaps_);
    next_send_[s] = t_ + eng_.interval(i);
    if (!rq)
      return;
    const server_model& m = servers_[s];
    const auto number = static_cast<unsigned>(eng_.stats(i).sent) - 1;
    if (std::find(m.lose.begin(), m.lose.end(), number) != m.lose.end() ||
        (number + 1) % m.answer_every != 0)
      return;
    if (lost(m.p.loss) || lost(m.p.loss))
      return;
    if (m.silent_from >= 0 && t_ >= m.silent_from && t_ < m.silent_to)
      return;
    const double t2 = t_ + m.p.forward + exponential(m.p.queue);
    const double t3 = t2 + 20e-6;
    const double arrived = t3 + m.p.back + exponential(m.p.queue);
    const double t4 = arrived + (lost(m.p.late_share) ? exponential(m.p.late) : 0.0);
    const double bias = m.bias + (m.step_at >= 0 && t2 >= m.step_at ? m.step_by : 0.0);
    ntp::packet r;
    r.version = 4;
    r.mode = static_cast<std::uint8_t>(ntp::mode::server);
    r.stratum = m.stratum;
    r.precision = -20;
    r.root_delay = ntp::to_short(ntp::from_seconds(m.root_delay));
    r.root_dispersion = ntp::to_short(ntp::from_seconds(m.root_dispersion));
    r.reference_id = m.reference_id;
    r.origin = rq->transmit;
    r.receive = *ntp::to_timestamp(base_ + ntp::from_seconds(t2 + bias), leaps_);
    r.transmit = *ntp::to_timestamp(base_ + ntp::from_seconds(t3 + bias), leaps_);
    r.reference = r.receive;
    if (m.kiss != 0 && t_ < m.kiss_until) {
      r.leap = 3;
      r.stratum = 0;
      r.reference_id = m.kiss;
    } else if (t_ < m.synchronized_from) {
      r.leap = 3;
      r.stratum = 16;
    }
    flight_.push_back({s, t4, r});
  }
  void arrive(std::size_t k) {
    const flight f = flight_[k];
    flight_.erase(flight_.begin() + static_cast<std::ptrdiff_t>(k));
    const auto out = eng_.reply(ids_[f.server], f.reply, local_now(), leaps_);
    if (out.reschedule)
      next_send_[f.server] = t_ + eng_.interval(ids_[f.server]);
    if (!out.adjust)
      return;
    if (chosen_.size() < servers_.size())
      chosen_.resize(servers_.size());
    if (chosen_wrong_.size() < servers_.size())
      chosen_wrong_.resize(servers_.size());
    for (std::size_t s = 0; s < servers_.size() && t_ >= count_from_; ++s) {
      const auto v = eng_.verdict_of(ids_[s]);
      if (v == ntp::candidate::verdict::survivor || v == ntp::candidate::verdict::system_peer) {
        ++chosen_[s];
        // Its filter's choice is a sample of the server's error (the stepper's step or
        // the liar's bias): more than half of it from the clock's offset.
        const double err = servers_[s].bias + servers_[s].step_by;
        if (err != 0.0 && fmath::fabs(eng_.filter(ids_[s]).offset()) > fmath::fabs(err) / 2)
          ++chosen_wrong_[s];
      }
    }
    if (out.adjust->what == ntp::adjustment::kind::stepped) {
      steer_ += out.adjust->step;
      if (steps_++ == 0)
        first_step_ = t_;
    }
    freq_ = out.adjust->frequency;
  }

  config cfg_;
  ntp::leap_table leaps_ = ntp::leap_table::builtin();
  clocksim::oscillator osc_;
  clocksim::normal_source rng_;
  ntp::engine<N> eng_;
  std::vector<server_model> servers_;
  ntp::instant base_;
  std::vector<std::size_t> ids_;
  std::vector<double> next_send_;
  std::vector<flight> flight_;
  std::vector<point> record_;
  std::vector<std::uint64_t> chosen_, chosen_wrong_;
  double t_ = 0.0, steer_ = 0.0, freq_ = 0.0, next_record_ = 0.0, first_step_ = -1;
  double count_from_ = 0.0;
  unsigned steps_ = 0;
};

// Summary of a record from `from` on: the mean time error (the asymmetry bias), the RMS
// about it, the largest deviation, and the largest |y|.
struct summary {
  double mean = 0, rms = 0, worst = 0, max_y = 0;
};
inline summary summarize(const std::vector<point>& r, double from, double to = 1e300) {
  summary s;
  double n = 0;
  for (const auto& p : r)
    if (p.t >= from && p.t < to) {
      s.mean += p.te;
      n += 1;
    }
  if (n == 0)
    return s;
  s.mean /= n;
  for (const auto& p : r)
    if (p.t >= from && p.t < to) {
      const double d = p.te - s.mean;
      s.rms += d * d;
      s.worst = fmath::fabs(d) > s.worst ? fmath::fabs(d) : s.worst;
      s.max_y = fmath::fabs(p.y) > s.max_y ? fmath::fabs(p.y) : s.max_y;
    }
  s.rms = fmath::sqrt(s.rms / n);
  return s;
}
// The first time from which |te - centre| stays below `bound` to the end of the record.
inline double settled_after(const std::vector<point>& r, double centre, double bound) {
  double t = 0;
  for (const auto& p : r)
    if (fmath::fabs(p.te - centre) >= bound)
      t = p.t;
  return t;
}
// The same for the frequency error averaged over `window` seconds (the change of the
// time error over it): the steering's own short-term frequency changes average out.
inline double frequency_settled_after(const std::vector<point>& r, double window, double bound) {
  double t = 0;
  std::size_t j = 0;
  for (std::size_t i = 0; i < r.size(); ++i) {
    while (j < i && r[j].t < r[i].t - window)
      ++j;
    if (r[i].t - r[j].t < window * 0.99)
      continue;
    const double y = (r[i].te - r[j].te) / (r[i].t - r[j].t);
    if (fmath::fabs(y) >= bound)
      t = r[i].t;
  }
  return t;
}
// The largest |te| from `from` on.
inline double largest_after(const std::vector<point>& r, double from) {
  double m = 0;
  for (const auto& p : r)
    if (p.t >= from && fmath::fabs(p.te) > m)
      m = fmath::fabs(p.te);
  return m;
}

} // namespace twin
