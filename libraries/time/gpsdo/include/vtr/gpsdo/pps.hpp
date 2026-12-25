// From PPS captures to phase measurements (design/hardware/gpsdo.md, gpsdo-hat.md).
//
// The GNSS receiver's PPS edge for GNSS second k is captured against the local oscillator,
// counted at a nominal capture_hz. The local clock's phase relative to GNSS time at that
// edge is
//
//   x_k = ((n_k - n_0) - (k - k_0) capture_hz) / capture_hz + qErr_k - delay
//
// with n the edge's capture count, (k_0, n_0) the first edge, qErr the receiver's
// reported quantization error for the edge (the correction to its emitted edge; zero
// when it reports none) and delay the calibrated antenna cable plus receiver delay. The
// counts are exact (whole counts plus a Q0.32 fraction); only the final conversion to
// seconds rounds.
//
// Two paths give n:
//   - the counter path, add(raw, ...): a free-running counter (240 MHz, say) latched by
//     the edge; the raw value is extended against the count expected from the seconds
//     elapsed. Whole counts.
//   - the TDC path, add(ref_time, ...): a time-to-digital converter referenced to the
//     oscillator (capture.hpp: tdc_converter), capture_hz then being the reference
//     frequency (10 MHz) and the count the converter's extended time, with its fraction.
//
// Both catch a misnumbered or missed edge the same way: the count difference must
// match the second difference within the oscillator's possible frequency error
// (max_offset, fractional), or the sample is refused. One instance takes one path.
#pragma once

#include <cstdint>
#include <optional>

#include <vtr/fmath/fmath.hpp>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/timebase/clock_map.hpp>

namespace vtr::gpsdo {

struct pps_config {
  std::uint64_t capture_hz = 240'000'000; // nominal counter (or reference) frequency, Hz
  double delay = 0.0;                     // antenna cable + receiver delay, s
  double max_offset = 1e-4;               // largest believable oscillator offset
};

struct phase_sample {
  bool valid = false;
  std::int64_t second = 0; // GNSS second k
  double phase = 0.0;      // local minus GNSS, s

  // Valid, and the phase is a number. What takes samples asks this: a NaN counts as no
  // pulse.
  [[nodiscard]] constexpr bool usable() const noexcept { return valid && fmath::isfinite(phase); }
};

template <unsigned CounterBits = 32>
class pps_phase {
public:
  constexpr explicit pps_phase(pps_config c) noexcept : c_(c) {}

  // The counter path. One captured edge: the raw counter value, the GNSS second it marks,
  // and the qErr reported for it (if any). The count is extended against the count
  // expected from the seconds elapsed since the last edge, so any gap (an outage of
  // hours) is resolved, as long as the oscillator's own phase moved less than half a
  // counter wrap meanwhile (8.9 s for 32 bits at 240 MHz: never, for an OCXO).
  constexpr phase_sample add(std::uint64_t raw, std::int64_t second,
                             std::optional<double> qerr) noexcept {
    constexpr std::uint64_t mask =
        CounterBits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << CounterBits) - 1;
    std::int64_t n;
    if (!started_) {
      n = static_cast<std::int64_t>(raw & mask);
    } else {
      const std::int64_t expected =
          n_last_.period + (second - k_last_) * static_cast<std::int64_t>(c_.capture_hz);
      n = expected + timebase::counter_extender<CounterBits>::wrap_diff(
                         raw & mask, static_cast<std::uint64_t>(expected) & mask);
    }
    return accept(ref_time{n, 0}, second, qerr);
  }

  // The TDC path: the edge's time in reference periods (capture_hz = the reference
  // frequency), already extended by the converter from its coarse window.
  constexpr phase_sample add(ref_time t, std::int64_t second, std::optional<double> qerr) noexcept {
    return accept(t, second, qerr);
  }

  // Where a second begins on the count, before its phase: the first edge's time and whole
  // seconds of capture_hz from there. A sample's phase is counted from here, so a pulse of
  // the oscillator's own is compared with GNSS time as (its time - grid(k)) - phase.
  // Nothing before the first edge.
  [[nodiscard]] constexpr std::optional<ref_time> grid(std::int64_t second) const noexcept {
    if (!started_)
      return std::nullopt;
    return n0_ + ref_time{(second - k0_) * static_cast<std::int64_t>(c_.capture_hz), 0};
  }

  // The delay from now on. The samples move by the old one less the new one, which what
  // takes them has to be told (zero_moved): it cannot tell it from a fault.
  constexpr void set_delay(double seconds) noexcept { c_.delay = seconds; }

  // Forgets the counter history (a new anchor: the next edge has phase qErr - delay).
  constexpr void restart() noexcept {
    started_ = false;
    refusing_ = false;
  }
  // Edges refused since construction: misnumbered, or with a qErr that is not finite.
  [[nodiscard]] constexpr std::uint64_t refused() const noexcept { return refused_; }
  // The variance of one counter-path capture's quantization (uniform over a count). The
  // TDC path's is the converter's (20 ps rms for the AS6500: 4e-22 s^2).
  [[nodiscard]] constexpr double quantization_variance() const noexcept {
    const double t = 1.0 / static_cast<double>(c_.capture_hz);
    return t * t / 12.0;
  }

private:
  static constexpr double abs_counts(ref_time v) noexcept {
    const double d = v.periods();
    return d < 0 ? -d : d;
  }
  // The largest residual change the oscillator can make over `gap` seconds, plus 1 ms of
  // slack for phase, in counts.
  [[nodiscard]] constexpr double allowed(std::int64_t gap) const noexcept {
    const double g = static_cast<double>(gap < 0 ? -gap : gap);
    return c_.max_offset * static_cast<double>(c_.capture_hz) * g +
           static_cast<double>(c_.capture_hz) * 1e-3;
  }

  constexpr phase_sample accept(ref_time n, std::int64_t second,
                                std::optional<double> qerr) noexcept {
    const bool started_now = !started_;
    if (!started_) {
      started_ = true;
      resid_last_ = {};
      n0_ = n;
      k0_ = second;
    }
    const std::int64_t dk = second - k0_;
    const ref_time residual =
        (n - n0_) - ref_time{dk * static_cast<std::int64_t>(c_.capture_hz), 0}; // counts
    // A wrong second number shows as a jump of about a whole second of counts in the
    // residual since the last accepted edge, which the oscillator can move by at most
    // max_offset per second between them (measured from the last edge, not the anchor:
    // a bound growing with the record would pass a whole second after 1e4 s, review
    // NM-3). A gap longer than 1 / max_offset (1e4 s) cannot tell a misnumbered edge.
    const std::int64_t gap = started_now ? 0 : second - k_last_;
    const ref_time jump = residual - resid_last_;
    const double max_jump = allowed(gap);
    // A refused edge leaves the bound above growing with the gap since the last accepted
    // one, so a receiver that keeps labelling its edges a second off would be accepted
    // once that gap passed 1e4 s (review M3T-4). While the edges keep to the track of the
    // last refused one (each within the oscillator's reach of it), they are that relabel
    // continuing, and refused however long it lasts; an edge back on the accepted track
    // ends it.
    const bool continues_refused =
        refusing_ && !started_now &&
        abs_counts(residual - resid_seen_) <= allowed(second - k_seen_) &&
        abs_counts(jump) > allowed(second - k_seen_);
    k_seen_ = second;
    resid_seen_ = residual;
    if (continues_refused || abs_counts(jump) > max_jump) {
      ++refused_;
      refusing_ = true;
      return {false, second, 0.0};
    }
    refusing_ = false;
    n_last_ = n;
    k_last_ = second;
    resid_last_ = residual;
    if (qerr && !fmath::isfinite(*qerr)) { // the edge is good, its phase cannot be told
      ++refused_;
      return {false, second, 0.0};
    }
    const double x =
        residual.periods() / static_cast<double>(c_.capture_hz) + qerr.value_or(0.0) - c_.delay;
    return {true, second, x};
  }

  pps_config c_;
  bool started_ = false;
  bool refusing_ = false; // the last edge seen was refused
  ref_time n0_{};
  std::int64_t k0_ = 0;
  ref_time n_last_{}; // the last accepted edge
  std::int64_t k_last_ = 0;
  ref_time resid_last_{}; // and its residual, counts
  std::int64_t k_seen_ = 0;
  ref_time resid_seen_{}; // the last edge seen, accepted or not
  std::uint64_t refused_ = 0;
};

} // namespace vtr::gpsdo
