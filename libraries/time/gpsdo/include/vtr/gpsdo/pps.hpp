// From PPS captures to phase measurements (design/hardware/gpsdo.md).
//
// The GNSS receiver's PPS edge for GNSS second k is captured by a free-running counter
// clocked from the local oscillator at a nominal capture_hz. The local clock's phase
// relative to GNSS time at that edge is
//
//   x_k = ((n_k - n_0) - (k - k_0) capture_hz) / capture_hz + qErr_k - delay
//
// with n the extended capture count, (k_0, n_0) the first edge, qErr the receiver's
// reported quantization error for the edge (the correction to its emitted edge; zero
// when it reports none) and delay the calibrated antenna cable plus receiver delay. The
// counts are exact integers; only the final conversion to seconds rounds.
//
// The counter arithmetic catches a misnumbered or missed edge: the count difference must
// match the second difference within the oscillator's possible frequency error
// (max_offset, fractional), or the sample is refused.
#pragma once

#include <cstdint>
#include <optional>

#include <vtr/timebase/clock_map.hpp>

namespace vtr::gpsdo {

struct pps_config {
  std::uint64_t capture_hz = 240'000'000; // nominal counter frequency (integer Hz)
  double delay = 0.0;                     // antenna cable + receiver delay, s
  double max_offset = 1e-4;               // largest believable oscillator offset
};

struct phase_sample {
  bool valid = false;
  std::int64_t second = 0; // GNSS second k
  double phase = 0.0;      // local minus GNSS, s
};

template <unsigned CounterBits = 32>
class pps_phase {
public:
  constexpr explicit pps_phase(pps_config c) noexcept : c_(c) {}

  // One captured edge: the raw counter value, the GNSS second it marks, and the qErr
  // reported for it (if any). The count is extended against the count expected from the
  // seconds elapsed since the last edge, so any gap (an outage of hours) is resolved, as
  // long as the oscillator's own phase moved less than half a counter wrap meanwhile
  // (8.9 s for 32 bits at 240 MHz: never, for an OCXO).
  constexpr phase_sample add(std::uint64_t raw, std::int64_t second,
                             std::optional<double> qerr) noexcept {
    constexpr std::uint64_t mask =
        CounterBits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << CounterBits) - 1;
    std::int64_t n;
    const bool started_now = !started_;
    if (!started_) {
      started_ = true;
      resid_last_ = 0;
      n = static_cast<std::int64_t>(raw & mask);
      n0_ = n;
      k0_ = second;
    } else {
      const std::int64_t expected =
          n_last_ + (second - k_last_) * static_cast<std::int64_t>(c_.capture_hz);
      n = expected + timebase::counter_extender<CounterBits>::wrap_diff(
                         raw & mask, static_cast<std::uint64_t>(expected) & mask);
    }
    const std::int64_t dk = second - k0_;
    const std::int64_t residual =
        (n - n0_) - dk * static_cast<std::int64_t>(c_.capture_hz); // counts
    // A wrong second number shows as a jump of about a whole second of counts in the
    // residual since the last accepted edge, which the oscillator can move by at most
    // max_offset per second between them (measured from the last edge, not the anchor:
    // a bound growing with the record would pass a whole second after 1e4 s, review
    // NM-3). A gap longer than 1 / max_offset (1e4 s) cannot tell a misnumbered edge.
    const std::int64_t gap = started_now ? 0 : second - k_last_;
    const std::int64_t jump = residual - resid_last_;
    const double max_jump =
        c_.max_offset * static_cast<double>(c_.capture_hz) *
            static_cast<double>(gap < 0 ? -gap : gap) +
        static_cast<double>(c_.capture_hz) * 1e-3; // plus 1 ms of slack for phase
    if (static_cast<double>(jump < 0 ? -jump : jump) > max_jump)
      return {false, second, 0.0};
    n_last_ = n;
    k_last_ = second;
    resid_last_ = residual;
    const double x = static_cast<double>(residual) / static_cast<double>(c_.capture_hz) +
                     qerr.value_or(0.0) - c_.delay;
    return {true, second, x};
  }

  // Forgets the counter history (a new anchor: the next edge has phase qErr - delay).
  constexpr void restart() noexcept { started_ = false; }
  // The variance of one capture's quantization (uniform over a count).
  [[nodiscard]] constexpr double quantization_variance() const noexcept {
    const double t = 1.0 / static_cast<double>(c_.capture_hz);
    return t * t / 12.0;
  }

private:
  pps_config c_;
  bool started_ = false;
  std::int64_t n0_ = 0, k0_ = 0;
  std::int64_t n_last_ = 0, k_last_ = 0; // the last accepted edge
  std::int64_t resid_last_ = 0;          // and its residual, counts
};

} // namespace vtr::gpsdo
