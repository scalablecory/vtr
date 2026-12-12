// RTT estimation and NewReno (RFC 9002 5, 7, B).
#include <vtr/quic/recovery.hpp>

namespace vtr::quic {

namespace {
duration abs_diff(duration a, duration b) noexcept { return a > b ? a - b : b - a; }
} // namespace

void rtt_estimator::update(duration latest, duration ack_delay, duration max_ack_delay,
                           bool handshake_confirmed, instant now) noexcept {
  if (latest < duration::zero())
    latest = duration::zero();
  latest_ = latest;
  if (!has_sample_) {
    has_sample_ = true;
    first_sample_ = now;
    min_ = latest;
    smoothed_ = latest;
    var_ = latest / 2;
    return;
  }
  if (latest < min_)
    min_ = latest;
  if (handshake_confirmed && ack_delay > max_ack_delay)
    ack_delay = max_ack_delay;
  duration adjusted = latest;
  if (latest >= min_ + ack_delay)
    adjusted = latest - ack_delay;
  var_ = (var_ * 3 + abs_diff(smoothed_, adjusted)) / 4;
  smoothed_ = (smoothed_ * 7 + adjusted) / 8;
}

duration rtt_estimator::pto_base() const noexcept {
  const duration v = var_ * 4;
  return smoothed_ + (v > granularity ? v : granularity);
}

duration rtt_estimator::loss_delay() const noexcept {
  const duration m = latest_ > smoothed_ ? latest_ : smoothed_;
  const duration d = m * 9 / 8;
  return d > granularity ? d : granularity;
}

void new_reno::reset(std::size_t max_datagram) noexcept {
  mds_ = max_datagram;
  // kInitialWindow: min(10 * mds, max(14720, 2 * mds)) (7.2).
  const std::uint64_t ten = 10 * std::uint64_t{mds_};
  const std::uint64_t floor = 2 * std::uint64_t{mds_} > 14720 ? 2 * std::uint64_t{mds_} : 14720;
  cwnd_ = ten < floor ? ten : floor;
  ssthresh_ = ~std::uint64_t{0};
  in_flight_ = 0;
  ca_acked_ = 0;
  has_recovery_ = false;
}

void new_reno::on_discarded(std::size_t bytes) noexcept {
  in_flight_ = in_flight_ > bytes ? in_flight_ - bytes : 0;
}

void new_reno::on_acked(std::size_t bytes, instant sent, bool app_limited) noexcept {
  on_discarded(bytes);
  if (app_limited || in_recovery(sent))
    return;
  constexpr std::uint64_t cap = std::uint64_t{1} << 40; // a window far past any path
  if (cwnd_ < ssthresh_) {
    cwnd_ = cwnd_ + bytes > cap ? cap : cwnd_ + bytes;
    return;
  }
  // Congestion avoidance: one datagram per window's worth acknowledged (RFC 3465 2.1).
  ca_acked_ += bytes;
  if (ca_acked_ >= cwnd_) {
    ca_acked_ -= cwnd_;
    cwnd_ = cwnd_ + mds_ > cap ? cap : cwnd_ + mds_;
  }
}

void new_reno::on_congestion_event(instant sent, instant now) noexcept {
  if (in_recovery(sent))
    return;
  recovery_start_ = now;
  has_recovery_ = true;
  ssthresh_ = cwnd_ / 2;
  cwnd_ = ssthresh_ > minimum_window() ? ssthresh_ : minimum_window();
  ca_acked_ = 0;
}

void new_reno::on_persistent_congestion() noexcept {
  cwnd_ = minimum_window();
  has_recovery_ = false;
  ca_acked_ = 0;
}

} // namespace vtr::quic
