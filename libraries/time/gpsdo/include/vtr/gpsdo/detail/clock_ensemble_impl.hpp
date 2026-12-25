// The bodies of clock_ensemble.hpp's functions. Their declarations and contracts are in
// `../clock_ensemble.hpp`, which includes this file at its end; included first, it includes
// clock_ensemble.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/gpsdo/clock_ensemble.hpp> // IWYU pragma: keep

namespace vtr::gpsdo {

template <std::size_t N, std::size_t G>
constexpr bool clock_ensemble<N, G>::valid(const config& c) noexcept {
  if (!(c.tau > 0) || !source_monitor::valid(c.monitor))
    return false;
  for (std::size_t i = 0; i < N; ++i) {
    const member_config& m = c.members[i];
    if (!(m.variance > 0) || m.bias_variance < 0 || m.bias_noise < 0)
      return false;
    if (m.group >= static_cast<int>(G) || m.group < -1)
      return false;
    if (m.same_clock != -1) {
      if (m.same_clock < 0 || m.same_clock >= static_cast<int>(N) ||
          m.same_clock == static_cast<int>(i) || m.role != member_role::oscillator)
        return false;
      const member_config& o = c.members[static_cast<std::size_t>(m.same_clock)];
      if (o.role != member_role::oscillator || o.same_clock != -1)
        return false;
    }
    if (m.role == member_role::derived && m.group != -1)
      return false;
  }
  for (const group_config& g : c.groups)
    if (!(g.variance > 0) || g.correlation < 0 || !(g.correlation < 1))
      return false;
  return true;
}

template <std::size_t N, std::size_t G>
clock_ensemble<N, G>::clock_ensemble(const config& c) noexcept : c_(c) {
  VTR_ASSERT(valid(c));
  for (auto& m : mon_)
    m = source_monitor(c.monitor);
  std::array<double, states> p0{};
  p0[0] = 1e-6;
  p0[1] = c.local_frequency_variance;
  p0[2] = c.local_drift_variance;
  for (std::size_t i = 0; i < N; ++i) {
    const std::size_t b = block(i);
    p0[b] = p0[b + 1] = p0[b + 2] = 1.0; // inert unless used below
    const member_config& m = c.members[i];
    if (own_clock(i)) {
      p0[b] = 1e-6;
      p0[b + 1] = m.frequency_variance;
      p0[b + 2] = m.drift_variance;
    } else if (has_offset(i)) {
      p0[b] = m.bias_variance > 0 ? m.bias_variance : pinned;
    }
  }
  for (std::size_t g = 0; g < G; ++g)
    p0[group_state(g)] = c.groups[g].variance;
  kf_.init(vec{}, mat::diagonal(p0));
}

template <std::size_t N, std::size_t G>
ensemble_epoch clock_ensemble<N, G>::update(const std::array<phase_sample, N>& z) noexcept {
  predict();
  for (std::size_t i = 0; i < N; ++i) {
    member_status& s = st_[i];
    s.absent = s.present ? 0 : s.absent; // last epoch's presence ended a gap
    s.present = z[i].usable();
    s.used = false;
    s.kind = fault::none;
    s.residual = s.innovation_variance = s.gain = 0.0;
    if (!s.present)
      ++s.absent;
  }
  ensemble_epoch out;
  constexpr int passes = 4;
  for (int pass = 0; pass < passes; ++pass)
    for (std::size_t i = 0; i < N; ++i)
      if (st_[i].present && pass_of(i) == pass)
        process(i, z[i].phase);
  for (const member_status& s : st_)
    out.used += s.used ? 1 : 0;
  out.fault = attribute();
  return out;
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::applied_local(double change) noexcept {
  vec d{};
  d[1] = change;
  kf_.shift(d);
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::zero_moved(double change) noexcept {
  vec d{};
  d[0] = change;
  for (std::size_t i = 0; i < N; ++i)
    if (own_clock(i))
      d[block(i)] = change;
  kf_.shift(d);
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::expect_noise(std::size_t which, double variance,
                                        double bias_allowance) noexcept {
  c_.members[which].variance = variance;
  mon_[which].allow(bias_allowance);
}

template <std::size_t N, std::size_t G>
ensemble_time clock_ensemble<N, G>::time() const noexcept {
  ensemble_time t;
  const vec& x = kf_.state();
  t.phase = x[0];
  t.frequency = x[1];
  t.drift = x[2];
  for (std::size_t i = 0; i < 3; ++i)
    for (std::size_t j = 0; j < 3; ++j)
      t.covariance(i, j) = cov(i, j);
  return t;
}

template <std::size_t N, std::size_t G>
member_estimate clock_ensemble<N, G>::member(std::size_t i) const noexcept {
  member_estimate e;
  const vec& x = kf_.state();
  const std::size_t b = block(i);
  if (own_clock(i)) {
    e.phase = x[b];
    e.frequency = x[b + 1];
    e.drift = x[b + 2];
    e.phase_variance = kf_.variance(b);
    e.frequency_variance = kf_.variance(b + 1);
  } else if (has_offset(i)) {
    e.offset = x[b];
    e.offset_variance = kf_.variance(b);
  }
  return e;
}

template <std::size_t N, std::size_t G>
int clock_ensemble<N, G>::source_of(std::size_t i) const noexcept {
  const member_config& m = c_.members[i];
  if (m.same_clock >= 0)
    return source_of(static_cast<std::size_t>(m.same_clock));
  if (m.group >= 0)
    return static_cast<int>(N) + m.group;
  return static_cast<int>(i);
}

template <std::size_t N, std::size_t G>
constexpr bool clock_ensemble<N, G>::own_clock(std::size_t i) const noexcept {
  return c_.members[i].role == member_role::oscillator && c_.members[i].same_clock < 0;
}

template <std::size_t N, std::size_t G>
constexpr bool clock_ensemble<N, G>::has_offset(std::size_t i) const noexcept {
  const member_config& m = c_.members[i];
  return m.role == member_role::reference ||
         (m.role == member_role::oscillator && m.same_clock >= 0);
}

template <std::size_t N, std::size_t G>
int clock_ensemble<N, G>::pass_of(std::size_t i) const noexcept {
  const member_config& m = c_.members[i];
  if (m.role == member_role::reference)
    return 0;
  if (m.role == member_role::derived)
    return 3;
  return m.same_clock < 0 ? 1 : 2;
}

template <std::size_t N, std::size_t G>
std::size_t clock_ensemble<N, G>::clock_state(std::size_t i) const noexcept {
  const int o = c_.members[i].same_clock;
  return block(o >= 0 ? static_cast<std::size_t>(o) : i);
}

template <std::size_t N, std::size_t G>
auto clock_ensemble<N, G>::row(std::size_t i) const noexcept -> vec {
  vec h{};
  const member_config& m = c_.members[i];
  h[0] = 1;
  if (m.role == member_role::oscillator)
    h[clock_state(i)] = -1;
  if (has_offset(i))
    h[block(i)] = -1;
  if constexpr (G > 0)
    if (m.group >= 0)
      h[group_state(static_cast<std::size_t>(m.group))] = -1;
  return h;
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::predict() noexcept {
  mat f = mat::identity(), q{};
  put_clock(f, q, 0, c_.local);
  for (std::size_t i = 0; i < N; ++i) {
    if (own_clock(i))
      put_clock(f, q, block(i), c_.members[i].noise);
    else if (has_offset(i))
      q(block(i), block(i)) = c_.members[i].bias_noise * c_.tau;
  }
  for (std::size_t g = 0; g < G; ++g) {
    const group_config& gc = c_.groups[g];
    const std::size_t k = group_state(g);
    f(k, k) = gc.correlation;
    q(k, k) = gc.variance * (1 - gc.correlation * gc.correlation);
  }
  kf_.predict(f, q);
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::put_clock(mat& f, mat& q, std::size_t at,
                                     const estimation::clock_noise& n) const noexcept {
  const auto f3 = estimation::clock_transition(c_.tau);
  const auto q3 = estimation::clock_process_noise(n, c_.tau);
  for (std::size_t i = 0; i < 3; ++i)
    for (std::size_t j = 0; j < 3; ++j) {
      f(at + i, at + j) = f3(i, j);
      q(at + i, at + j) = q3(i, j);
    }
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::process(std::size_t i, double z) noexcept {
  member_status& s = st_[i];
  const member_config& m = c_.members[i];
  if (m.role == member_role::derived) {
    const verdict v = mon_[i].assess({z - expected_[i], m.variance});
    s.residual = z - expected_[i];
    s.innovation_variance = m.variance;
    s.kind = v.kind;
    s.state = v.state;
    if (v.reacquire)
      mon_[i].accept(); // the output settled at a new offset: watched from there
    s.started = true;
    return;
  }
  if (!s.started || (own_clock(i) && s.absent >= c_.reinit_after)) {
    if (!start(i, z))
      return; // a same-clock member waits for its clock
  }
  const vec h = row(i);
  const auto inn = kf_.preview(h, z, m.variance);
  s.residual = inn.residual;
  s.innovation_variance = inn.variance;
  const verdict v = mon_[i].assess(inn);
  s.kind = v.kind;
  s.state = v.state;
  if (v.reacquire) {
    reacquire(i, v);
    mon_[i].accept();
    s.state = mon_[i].state();
  } else if (v.use) {
    s.gain = gain(h, inn.variance);
    kf_.update(h, z, m.variance);
    s.used = true;
  }
}

template <std::size_t N, std::size_t G>
bool clock_ensemble<N, G>::start(std::size_t i, double z) noexcept {
  const member_config& m = c_.members[i];
  vec x = kf_.state();
  // With no groups the branch is not compiled: GCC's -Warray-bounds (-Os, Cortex-M)
  // otherwise sees an index past the state for a group that cannot exist.
  double common = 0.0;
  if constexpr (G > 0)
    if (m.group >= 0)
      common = x[group_state(static_cast<std::size_t>(m.group))];
  const std::size_t b = block(i);
  if (m.role == member_role::reference) {
    if (!time_started_) {
      // The first time reference sets time: the local oscillator and every clock
      // already started move together (their differences were measured).
      const double delta = z + x[b] + common - x[0];
      x[0] += delta;
      for (std::size_t j = 0; j < N; ++j)
        if (own_clock(j) && st_[j].started)
          x[block(j)] += delta;
      time_started_ = true;
    } else if (m.bias_variance > 0) {
      x[b] = x[0] - z - common;
    }
    kf_.set_state(x);
  } else if (own_clock(i)) {
    std::array<double, states> prior{};
    prior[b] = 1e-6;
    prior[b + 1] = m.frequency_variance;
    prior[b + 2] = m.drift_variance;
    restart(prior);
    x = kf_.state();
    x[b] = x[0] - z - common;
    x[b + 1] = x[1]; // nominal: the local oscillator's rate until measured
    x[b + 2] = 0;
    kf_.set_state(x);
  } else { // same-clock
    const std::size_t o = static_cast<std::size_t>(m.same_clock);
    if (!st_[o].started)
      return false;
    if (m.bias_variance > 0) {
      std::array<double, states> prior{};
      prior[b] = m.bias_variance;
      restart(prior);
      x = kf_.state();
      x[b] = x[0] - x[block(o)] - z - common;
      kf_.set_state(x);
    }
  }
  mon_[i] = source_monitor(c_.monitor);
  st_[i].started = true;
  st_[i].state = source_state::healthy;
  return true;
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::reacquire(std::size_t i, const verdict& v) noexcept {
  const member_config& m = c_.members[i];
  const double dy = v.rate / c_.tau;
  // The new offset is known no better than the member's predicted variance, which holds
  // the uncertainty of what it is read against as well as its own noise: a 10 MHz
  // re-aligned against a box phase its PPS just set must stay free to follow the PPS's
  // later correction, or the two disagree for good and the PPS is quarantined again.
  const double reopen = 4 * std::max(m.variance, st_[i].innovation_variance);
  vec delta{};
  std::array<double, states> open{};
  if (m.role == member_role::reference && !other_reference_healthy(i)) {
    // The only trusted time reference moved: every clock is measured against it, so all
    // re-align (as ensemble.hpp and discipline do), and their uncertainty re-opens.
    delta[0] = v.offset;
    delta[1] = dy;
    open[0] = reopen;
    open[1] = 1e-18;
    for (std::size_t j = 0; j < N; ++j)
      if (own_clock(j) && st_[j].started) {
        delta[block(j)] = v.offset;
        delta[block(j) + 1] = dy;
        open[block(j)] = reopen;
        open[block(j) + 1] = 1e-18;
      }
  } else if (own_clock(i)) {
    delta[block(i)] = -v.offset; // z = x_L - x_i
    delta[block(i) + 1] = -dy;
    open[block(i)] = reopen;
    open[block(i) + 1] = 1e-18;
  } else {
    // A reference among healthy ones, or a same-clock output: its own offset moved.
    delta[block(i)] = -v.offset;
    open[block(i)] = reopen;
  }
  kf_.predict(mat::identity(), mat::diagonal(open)); // P + diag(open), in UD form
  kf_.shift(delta);
  // A quarantined member whose prediction this moved was watched against the old one:
  // its window would mix residuals from before and after the shift and offer a wrong
  // offset, so its watch starts again.
  // (A time shift moves the local oscillator and every clock together: the oscillators'
  // predictions, differences of the two, do not move.)
  for (std::size_t j = 0; j < N; ++j)
    if (j != i && c_.members[j].role != member_role::derived && linalg::dot(row(j), delta) != 0.0)
      mon_[j].rewatch();
}

template <std::size_t N, std::size_t G>
bool clock_ensemble<N, G>::other_reference_healthy(std::size_t i) const noexcept {
  for (std::size_t j = 0; j < N; ++j)
    if (j != i && c_.members[j].role == member_role::reference && source_of(j) != source_of(i) &&
        st_[j].present && st_[j].started && mon_[j].state() == source_state::healthy)
      return true;
  return false;
}

template <std::size_t N, std::size_t G>
void clock_ensemble<N, G>::restart(const std::array<double, states>& prior) noexcept {
  mat f = mat::identity();
  for (std::size_t k = 0; k < states; ++k)
    if (prior[k] > 0)
      f(k, k) = 0;
  kf_.predict(f, mat::diagonal(prior));
}

template <std::size_t N, std::size_t G>
double clock_ensemble<N, G>::gain(const vec& h, double s) const noexcept {
  const auto& u = kf_.u();
  const auto& d = kf_.d();
  double ph0 = 0;
  for (std::size_t k = 0; k < states; ++k) {
    double fk = 0;
    for (std::size_t j = 0; j <= k; ++j)
      fk += u(j, k) * h[j];
    ph0 += u(0, k) * d[k] * fk;
  }
  return s > 0 ? ph0 / s : 0.0;
}

template <std::size_t N, std::size_t G>
double clock_ensemble<N, G>::cov(std::size_t i, std::size_t j) const noexcept {
  const auto& u = kf_.u();
  const auto& d = kf_.d();
  double s = 0;
  for (std::size_t k = (i > j ? i : j); k < states; ++k)
    s += u(i, k) * d[k] * u(j, k);
  return s;
}

template <std::size_t N, std::size_t G>
attribution clock_ensemble<N, G>::attribute() const noexcept {
  attribution a;
  std::size_t present = 0, faulted = 0;
  int first = -1, first_source = -1;
  bool one_source = true, several_sources_present = false;
  int some_source = -1;
  for (std::size_t i = 0; i < N; ++i) {
    const member_status& s = st_[i];
    if (!s.present || !s.started)
      continue;
    const bool bad = s.kind == fault::outlier || s.kind == fault::step;
    const int src = source_of(i);
    if (c_.members[i].role != member_role::derived) {
      ++present;
      if (some_source < 0)
        some_source = src;
      else if (src != some_source)
        several_sources_present = true;
    }
    if (!bad)
      continue;
    ++faulted;
    if (first < 0) {
      first = static_cast<int>(i);
      first_source = src;
    } else if (src != first_source) {
      one_source = false;
    }
  }
  if (faulted == 0)
    return a;
  // Every present (non-derived) member faulted, across independent sources: the local
  // oscillator, common to every measurement.
  std::size_t faulted_measuring = 0;
  for (std::size_t i = 0; i < N; ++i) {
    const member_status& s = st_[i];
    if (s.present && s.started && c_.members[i].role != member_role::derived &&
        (s.kind == fault::outlier || s.kind == fault::step))
      ++faulted_measuring;
  }
  if (present >= 2 && faulted_measuring == present && several_sources_present) {
    a.kind = blame::local;
    return a;
  }
  a.member = first;
  if (faulted == 1) {
    a.kind = blame::member;
  } else if (one_source) {
    a.kind = blame::source;
    a.source = first_source;
  } else {
    a.kind = blame::several;
  }
  return a;
}

} // namespace vtr::gpsdo
