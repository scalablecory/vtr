// "PPS was at your clock X": where the count of the Pi's clock stood when a second began.
//
// An edge picker times one edge of the Pi's clock at each arm, a hundred a second. From
// one to the next the number of whole cycles is known (gpsdo::frequency_phase), so every
// edge has its number; the first one is 0. A line through the edges within a quarter of a
// second of the instant asked for says where the count stood at it, between two edges
// too: the noise of one edge averages out, and the crystal hardly turns in that time.
//
// When the clock stops there is no count. When it comes back nobody can know how many cycles
// were missed, and the count begins again at 0.
//
// A clock of another frequency than the one agreed mostly gives no count either, but not
// always: one that is faster by a whole number of cycles from arm to arm (a multiple of
// 100 Hz, give or take 10) looks like the right one, and is counted as if it were. The
// dividers of one Pi model used on another are none of these. A slower one comes later than
// it should at some arms (doubt()).
#pragma once

#include <cstdint>
#include <optional>

#include <vtr/gpsdo/capture.hpp>

namespace vtr::gpsdo_hat {

// Counts the Pi's clock from its picked edges: see the head of this file.
class pi_clock_counter {
public:
  // A line through fewer edges than this says too little about the instant.
  static constexpr std::uint32_t least_edges = 8;
  static constexpr double reach = 0.25; // s before and after the instant

  // The clock's nominal frequency; 0 for no clock, which gives no count.
  pi_clock_counter(const gpsdo::frequency_config& unwrap, std::uint64_t hz) noexcept
      : cycles_(unwrap), reference_hz_(static_cast<double>(unwrap.reference_hz)),
        hz_(static_cast<double>(hz)) {}

  // About when the next second begins, in reference time (within a millisecond or so, from
  // the second before). The edges near it are the ones that count.
  void expect(gpsdo::ref_time instant) noexcept {
    about_ = instant;
    doubtful_ = false;
    clear();
  }
  // An edge came that cannot be this clock's: no count for this second.
  void doubt() noexcept { doubtful_ = true; }

  void edge(gpsdo::ref_time at) noexcept {
    if (hz_ == 0)
      return;
    const gpsdo::input_phase p = cycles_.add(at);
    if (!p.valid) { // the next ones may fit by chance
      doubt();
      return;
    }
    if (p.segment != segment_) { // the cycles missed are not known: another count
      segment_ = p.segment;
      clear();
    }
    if (!about_)
      return;
    const double t = (at - *about_).periods() / reference_hz_;
    if (t < -reach || t > reach)
      return;
    if (n_ == 0)
      first_phase_ = p.phase;
    const double x = p.phase - first_phase_;
    ++n_;
    t_ += t;
    x_ += x;
    tt_ += t * t;
    tx_ += t * x;
    last_ = at;
    last_edge_ = p.edges;
    last_x_ = x;
  }

  // The count at `instant`: whole cycles, and the fraction in 2^-32 of one. Nothing without
  // enough edges near the expected instant, or with one in the second that was not the
  // clock's.
  [[nodiscard]] std::optional<gpsdo::ref_time> at(gpsdo::ref_time instant) const noexcept {
    if (!about_ || doubtful_ || n_ < least_edges)
      return std::nullopt;
    const double n = n_;
    const double spread = tt_ - t_ * t_ / n;
    if (!(spread > 0))
      return std::nullopt;
    const double slope = (tx_ - t_ * x_ / n) / spread;
    const double t = (instant - *about_).periods() / reference_hz_;
    if (t < -reach || t > reach)
      return std::nullopt;
    const double x = x_ / n + slope * (t - t_ / n);
    // The phase is the reference's time less the clock's: what is left is the clock's own.
    const double since_last = (instant - last_).periods() / reference_hz_ - (x - last_x_);
    const auto q32 = static_cast<std::int64_t>(since_last * hz_ * 0x1p32);
    const gpsdo::ref_time count = gpsdo::ref_time{last_edge_, 0} + gpsdo::ref_time::from_q32(q32);
    if (count.period < 0) // before the first edge
      return std::nullopt;
    return count;
  }

private:
  void clear() noexcept {
    n_ = 0;
    t_ = x_ = tt_ = tx_ = 0;
  }

  gpsdo::frequency_phase cycles_;
  double reference_hz_;
  double hz_;
  std::uint32_t segment_ = 0;
  std::optional<gpsdo::ref_time> about_; // the instant expected
  bool doubtful_ = false;                // an edge since then did not fit the clock
  // The edges near it: their times from it and their phases from the first one's, summed.
  std::uint32_t n_ = 0;
  double first_phase_ = 0;
  double t_ = 0, x_ = 0, tt_ = 0, tx_ = 0;
  // The latest of them.
  gpsdo::ref_time last_{};
  std::int64_t last_edge_ = 0;
  double last_x_ = 0;
};

} // namespace vtr::gpsdo_hat
