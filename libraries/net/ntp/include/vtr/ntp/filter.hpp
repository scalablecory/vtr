// The per-source clock filter of full NTP (RFC 5905 10): the last eight samples of one
// association, the one of least delay chosen (the sample whose offset the queues
// disturbed least), the peer's dispersion (the samples' own, grown at PHI since they
// were taken, weighted 1/2, 1/4, ...) and jitter (the RMS offset difference from the
// chosen one). Sans-I/O and allocation-free; offsets and delays are double seconds
// (exact durations are kept by the client; a filter needs 1e-16 relative, not 2^-64 s).
//
// Differences from RFC 5905's reference code, each documented at its place:
// - Stored offsets are moved with the local clock (shift()): the engine shifts every
//   filter by what it steered and by its estimate of the clock's residual frequency, so
//   a sample chosen several polls after it was taken is still current (RFC 5905 avoids
//   the issue by never using a sample older than the last one used; this filter still
//   reports when its choice is new, and the engine keeps that rule for the discipline).
// - The popcorn spike suppressor of RFC 5905 10 (a new choice more than SGATE jitters
//   from the last output, within two polls of it, is held back) is kept.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>

#include <vtr/fmath/fmath.hpp>
#include <vtr/ntp/packet.hpp>

namespace vtr::ntp {

// RFC 5905 7.3 and A.1.1.
inline constexpr double phi = 15e-6;     // frequency tolerance, s/s
inline constexpr double maxdisp = 16.0;  // s
inline constexpr double mindisp = 0.005; // s
inline constexpr double maxdist = 1.5;   // s: the largest root distance a candidate may have
inline constexpr double sgate = 3.0;     // the spike gate, in jitters
inline constexpr std::size_t nstage = 8;
// clock_filter::sample_variance's, chosen in the twin (3 to 5 samples, ratios 2 to 5
// tried). Smaller ones ignore more of a loaded host's lateness, but take ordinary queueing
// for lateness too; with these, decision 0056's bounds hold as often as with the whole
// jitter.
inline constexpr std::size_t calm_samples = 5;
inline constexpr double calm_ratio = 3.0;

// A duration as double seconds, and back (to 2^-32 s, for |s| below 2^31).
constexpr double to_seconds(duration d) noexcept { return d.seconds_double(); }
constexpr duration from_seconds(double s) noexcept {
  const double scaled = s * 0x1p32;
  const auto n = static_cast<std::int64_t>(scaled < 0 ? scaled - 0.5 : scaled + 0.5);
  return duration::from_q64(timebase::q64(n) << 32);
}
// 2^p seconds, for a precision or poll exponent (8 bits on the wire): the double whose
// exponent field is p, so exact. `p` from -1022 to 1023, the normal numbers' exponents.
constexpr double exp2_seconds(int p) noexcept {
  static_assert(std::numeric_limits<double>::is_iec559);
  return std::bit_cast<double>(static_cast<std::uint64_t>(p + 1023) << 52);
}

// One accepted exchange, as the filter takes it.
struct observation {
  double offset = 0.0;     // s, server minus local
  double delay = 0.0;      // s, >= 0
  double dispersion = 0.0; // s: the sample's own (both precisions plus PHI over the exchange)
  instant time{};          // when it was received, on the local clock
};

class clock_filter {
public:
  // What the filter says after a sample or a miss.
  struct output {
    double offset = 0.0, delay = 0.0;
    instant time{};     // when the chosen sample was received
    bool fresh = false; // the choice is newer than the last output used (RFC 5905 10)
  };

  // A new sample at its own receive time (taken as now: the older stages' dispersion is
  // grown to it). `precision` (s) floors the jitter; `allowance` (s) widens the spike
  // gate by what the clock may have moved since the last choice that nobody accounted
  // for (the caller's frequency uncertainty times the interval).
  constexpr output add(const observation& o, double precision, double allowance = 0.0) noexcept {
    age(o.time);
    push({o.offset, o.delay, o.dispersion, o.time, true});
    return choose(precision, allowance);
  }
  // A poll with no reply (RFC 5905 10's clock_filter(0, 0, MAXDISP)): an empty stage is
  // shifted in, so a silent source's dispersion grows towards MAXDISP.
  constexpr void miss(instant now) noexcept {
    age(now);
    push({0.0, maxdisp, maxdisp, now, false});
  }
  // Every stored offset moves by d (s): the local clock moved by -d against the servers
  // (a step or a slew of -d, or its residual frequency over an interval).
  constexpr void shift(double d) noexcept {
    for (auto& s : stage_)
      if (s.valid)
        s.offset += d;
    if (have_)
      last_.offset += d;
  }
  // The local clock was stepped by `by`: every stored time moves with it, so each
  // sample's age, and the dispersion grown since the last update, stay what they were
  // (without it a step of S seconds would age every sample by S).
  constexpr void move_times(duration by) noexcept {
    for (auto& s : stage_)
      s.time = s.time + by;
    if (have_)
      last_.time = last_.time + by;
    if (started_)
      updated_ = updated_ + by;
  }
  constexpr void clear() noexcept { *this = clock_filter{}; }

  // The chosen sample (offset at its time, shifted since), its delay and time.
  [[nodiscard]] constexpr double offset() const noexcept { return last_.offset; }
  [[nodiscard]] constexpr double delay() const noexcept { return last_.delay; }
  [[nodiscard]] constexpr instant time() const noexcept { return last_.time; }
  [[nodiscard]] constexpr bool has_output() const noexcept { return have_; }
  [[nodiscard]] constexpr double jitter() const noexcept { return jitter_; }
  // The variance (s^2) of the offset of a sample of this source with this delay, for the
  // clock discipline: how late the sample is, and what all of the source's samples share.
  // - A sample e later than the least delay is off by up to e / 2, and by just that when
  //   all of e was on one way, as when the host reads its clock late: e^2 / 4.
  // - The source's own noise: half the square of the jitter, a difference of two samples
  //   having twice the variance of one. But at most `calm_ratio` times the jitter of the
  //   `calm_samples` of least delay counts: a few samples that came late raise the jitter
  //   until eight more have come, and say nothing against the samples between.
  [[nodiscard]] constexpr double sample_variance(double delay) const noexcept {
    const double excess = delay > last_.delay ? delay - last_.delay : 0.0;
    return excess * excess / 4 + noise_;
  }
  // The peer dispersion epsilon at `now` (RFC 5905 10: sum of eps_i / 2^(i+1) over the
  // stages sorted by delay, each grown at PHI since `updated`).
  [[nodiscard]] constexpr double dispersion(instant now) const noexcept {
    return dispersion_ + phi * to_seconds(now - updated_);
  }
  [[nodiscard]] constexpr std::size_t valid_samples() const noexcept {
    std::size_t n = 0;
    for (const auto& s : stage_)
      n += s.valid ? 1 : 0;
    return n;
  }

private:
  struct stage {
    double offset = 0.0, delay = maxdisp, dispersion = maxdisp;
    instant time{};
    bool valid = false;
  };

  constexpr void age(instant now) noexcept {
    if (started_) {
      const double dt = to_seconds(now - updated_);
      if (dt > 0)
        for (auto& s : stage_)
          s.dispersion = s.dispersion + phi * dt > maxdisp ? maxdisp : s.dispersion + phi * dt;
    }
    started_ = true;
    updated_ = now;
  }
  constexpr void push(const stage& s) noexcept {
    for (std::size_t i = nstage - 1; i > 0; --i)
      stage_[i] = stage_[i - 1];
    stage_[0] = s;
  }
  constexpr output choose(double precision, double allowance) noexcept {
    // Indices sorted by delay, stages without a sample (or dispersion >= MAXDISP) last.
    std::array<std::size_t, nstage> idx{};
    for (std::size_t i = 0; i < nstage; ++i)
      idx[i] = i;
    const auto key = [&](std::size_t i) {
      const stage& s = stage_[i];
      return s.valid && s.dispersion < maxdisp ? s.delay : maxdisp + 1;
    };
    for (std::size_t i = 1; i < nstage; ++i) // insertion sort, stable: newer first on ties
      for (std::size_t j = i; j > 0 && key(idx[j]) < key(idx[j - 1]); --j) {
        const std::size_t t = idx[j];
        idx[j] = idx[j - 1];
        idx[j - 1] = t;
      }
    std::size_t n = 0;
    double eps = 0.0, w = 0.5;
    for (std::size_t k = 0; k < nstage; ++k, w *= 0.5) {
      const stage& s = stage_[idx[k]];
      const bool ok = s.valid && s.dispersion < maxdisp;
      n += ok ? 1 : 0;
      eps += (ok ? s.dispersion : maxdisp) * w;
    }
    dispersion_ = eps;
    output out;
    if (n == 0)
      return out;
    const stage& best = stage_[idx[0]];
    double sum = 0.0, calm = 0.0; // of all, and the mean square of the calm ones
    for (std::size_t k = 1; k < n; ++k) {
      const double d = best.offset - stage_[idx[k]].offset;
      sum += d * d;
      if (k < calm_samples)
        calm = sum / static_cast<double>(k);
    }
    const double mean = n > 1 ? sum / static_cast<double>(n - 1) : 0.0;
    const double most = calm_ratio * calm_ratio * calm;
    noise_ = (mean < most ? mean : most) / 2;
    const double j = fmath::sqrt(mean);
    // Popcorn spike suppressor (RFC 5905 10): a choice far from the last output, soon
    // after it, waits for confirmation. Its jitter is still learned.
    const bool newer = !have_ || last_.time < best.time;
    if (newer && have_ && jitter_ > 0 &&
        fmath::fabs(best.offset - last_.offset) > sgate * jitter_ + allowance &&
        to_seconds(best.time - last_.time) < 2 * poll_hint_) {
      jitter_ = j < precision ? precision : j;
      ++spikes_;
      out = {last_.offset, last_.delay, last_.time, false};
      return out;
    }
    jitter_ = j < precision ? precision : j;
    out = {best.offset, best.delay, best.time, newer};
    last_ = {best.offset, best.delay, best.dispersion, best.time, true};
    have_ = true;
    return out;
  }

public:
  // The poll interval (s) the spike suppressor compares with; the engine sets it.
  constexpr void set_poll_hint(double s) noexcept { poll_hint_ = s; }
  [[nodiscard]] constexpr std::uint64_t spikes() const noexcept { return spikes_; }

private:
  std::array<stage, nstage> stage_{};
  stage last_{};
  bool have_ = false, started_ = false;
  instant updated_{};
  double dispersion_ = maxdisp;
  double jitter_ = 0.0;
  double noise_ = 0.0; // sample_variance's second part (s^2), set by each choice
  double poll_hint_ = 64.0;
  std::uint64_t spikes_ = 0;
};

} // namespace vtr::ntp
