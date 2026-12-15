// ntp::engine's clock_select: the selection after a sample, the combined offset, each
// source's bias and the sample's variance handed to the discipline, and what a step does
// to the associations. Part of engine.hpp, which includes it after the class; included
// first, it includes engine.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/ntp/engine.hpp> // IWYU pragma: keep

namespace vtr::ntp {

template <std::size_t N, bool Interleaved>
constexpr std::optional<adjustment>
engine<N, Interleaved>::clock_select(instant now, std::size_t from, const observation& o,
                                     bool took) noexcept {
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
  const selection chosen = select_sources<N>(std::span<candidate>(c.data(), n));
  for (std::size_t k = 0; k < n; ++k)
    a_[owner[k]].verdict = c[k].result;
  if (!chosen.ok || chosen.survivors < cfg_.min_sources) {
    ++stats_.no_majority;
    return std::nullopt;
  }
  const std::size_t peer = owner[chosen.system_peer];
  have_peer_ = true;
  sys_peer_ = peer;
  sys_offset_ = chosen.offset;
  sys_jitter_ = chosen.jitter;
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
  double variance =
      excess * excess / 12 + src.filter.jitter() * src.filter.jitter() / 4 + prec * prec;
  // While the source's filter holds fewer than four samples its least delay means
  // little: at least the bound every exchange obeys (RFC 4330 5: within half the delay).
  if (src.filter.valid_samples() < 4) {
    const double half = o.delay / 2;
    variance = variance < half * half ? half * half : variance;
  }
  const double step_at = discipline_.config().step_threshold;
  const bool large = chosen.offset > step_at || chosen.offset < -step_at;
  double offset = chosen.offset;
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
    variance += fsig * fsig * age * age;
  } else {
    // The departure is measured against the combined offset of the moment (every
    // filter is kept current by the frequency correction), not against the clock's
    // prediction: the clock's own wander is common to both and cancels. But only once
    // the frequency is known (to `bias_frequency_sigma`): before, the filters are moved
    // with a frequency that is still wrong, their choices of different ages disagree by
    // that error times their age, and the 1/n average kept those first departures as
    // bias for hundreds of samples. Their slow decay fed the discipline a drifting
    // offset that it took for frequency, 2.5 ppm off at 3 sigma under 30% loss.
    if (src.filter.has_output() && discipline_.started() &&
        discipline_.frequency_sigma() < cfg_.bias_frequency_sigma) {
      const double e = src.filter.offset() - chosen.offset;
      ++src.bias_n;
      const double alpha = src.bias_n < 32 ? 1.0 / static_cast<double>(src.bias_n) : 1.0 / 32;
      src.bias += alpha * (e - src.bias);
    }
    offset = o.offset - src.bias;
  }
  const adjustment adj = discipline_.update(now, offset, variance, exp2_seconds(poll_));
  switch (adj.what) {
  case adjustment::kind::stepped: {
    ++stats_.steps;
    // The combined offset was measured on the old time: what is left of it after the step.
    sys_offset_ -= adj.step;
    // Every time kept is moved to the new time, so the step reads as no time passed: a
    // filter's sample times (its dispersion grows at PHI from them, and a step of years
    // would make every source unfit), the last event (the frequency correction would
    // apply over the step) and the last update.
    const duration by = from_seconds(adj.step);
    for (auto& a : a_)
      if (a.used) {
        a.filter.shift(-adj.step);
        a.filter.move_times(by);
        // A request in flight was stamped on the old time: its reply, arriving on the
        // new, would measure half the step (the sources polled together, as the burst
        // does, would step the clock back and forth).
        if (a.outstanding)
          a.t1 = a.t1 + by;
        if constexpr (Interleaved)
          a.x.have_prev = false; // its timestamps are on the old time
      }
    if (have_event_)
      event_ = event_ + by;
    updated_ = now + by;
    ++stats_.clock_updates;
    break;
  }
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

} // namespace vtr::ntp
