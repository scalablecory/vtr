// The congestion controller `cubic` (RFC 9438), which a build with VTR_TCP_CUBIC uses in place
// of `reno`. Included by <vtr/tcp/tcp.hpp>, which defines the build's feature macros, names the
// ABI namespace it lives in, and checks it against `congestion_controller`.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::tcp {
inline namespace VTR_TCP_ABI {

namespace detail {
// floor(cbrt(x)), bit by bit: integer only (the constrained targets have no FPU).
constexpr std::uint64_t icbrt(std::uint64_t x) noexcept {
  std::uint64_t r = 0;
  for (int s = 63; s >= 0; s -= 3) {
    r <<= 1;
    const std::uint64_t b = 3 * r * (r + 1) + 1;
    if ((x >> s) >= b) {
      x -= b << s;
      ++r;
    }
  }
  return r;
}
} // namespace detail

// CUBIC (RFC 9438): beta 0.7, C 0.4, with fast convergence and the Reno-friendly region.
// Slow start, NewReno recovery and the MSS and idle rules are Reno's. Integer arithmetic
// in milliseconds: W_cubic is within 0.01% of a long double reference over 100 s.
class cubic {
public:
  void init(std::uint32_t mss, std::uint32_t segments) noexcept {
    cwnd_ = segments * mss;
    ssthresh_ = 0xffffffffu;
    w_max_ = 0;
    epoch_ = no_epoch;
  }
  void on_ack(std::uint32_t n, std::uint32_t mss, std::uint32_t cap, time::instant now,
              time::duration rtt) noexcept {
    if (cwnd_ < ssthresh_) {
      grow(std::min(n, mss), cap); // slow start, as Reno
      return;
    }
    if (epoch_ == no_epoch) { // 4.2: the first ACK of congestion avoidance after a cut
      epoch_ = now;
      w_est_ = cwnd_;
      est_acc_ = ca_acc_ = 0;
      // K = cbrt((W_max - cwnd) / C) seconds, in ms: (W_max - cwnd) / mss * 2.5e9.
      k_ms_ = w_max_ > cwnd_ ? static_cast<std::int64_t>(detail::icbrt(
                                   std::uint64_t{w_max_ - cwnd_} * 2'500'000'000u / mss))
                             : 0;
      origin_ = std::max(w_max_, cwnd_);
    }
    // 4.3: the Reno-friendly estimate, alpha = 3 (1 - beta) / (1 + beta) = 9/17 segments
    // an RTT below W_max, one above it.
    const std::uint64_t den = std::uint64_t{17} * cwnd_;
    est_acc_ += std::uint64_t{n} * mss * (w_est_ < w_max_ ? 9u : 17u);
    w_est_ += est_acc_ / den; // 64 bits: a byte count it never reaches
    est_acc_ %= den;
    // W_cubic(t) = C (t - K)^3 + W_max, with C 0.4 segments/s^3 = 4e-10 segments/ms^3
    // (t - K clamped to 100 s, so that the micro-segment count fits 64 bits).
    auto w_cubic = [&](time::duration t) {
      const std::int64_t d = std::clamp<std::int64_t>(t.count_ms() - k_ms_, -100'000, 100'000);
      return static_cast<std::int64_t>(origin_) + d * d * d * 4 / 10'000 * mss / 1'000'000;
    };
    // 4.3: the Reno-friendly region is where W_cubic(t) is below W_est: Reno would be
    // faster.
    if (static_cast<std::uint64_t>(std::max<std::int64_t>(w_cubic(now - epoch_), 0)) < w_est_) {
      if (cwnd_ < w_est_)
        grow(static_cast<std::uint32_t>(std::min<std::uint64_t>(w_est_ - cwnd_, cap)), cap);
      return;
    }
    // 4.2: the target is W_cubic(t + RTT), within [cwnd, 1.5 cwnd].
    const std::int64_t w = w_cubic(now - epoch_ + rtt);
    const std::int64_t target = std::clamp<std::int64_t>(w, cwnd_, cwnd_ + cwnd_ / 2);
    // (target - cwnd) / cwnd an SMSS acknowledged, in bytes, the remainder carried.
    ca_acc_ += static_cast<std::uint64_t>(target - cwnd_) * n;
    const std::uint64_t inc = ca_acc_ / cwnd_;
    ca_acc_ %= cwnd_;
    grow(static_cast<std::uint32_t>(std::min<std::uint64_t>(inc, 0xffffffffu)), cap);
  }
  void on_triple_dup_ack(std::uint32_t flight, std::uint32_t mss) noexcept {
    cut(flight, mss);
    cwnd_ = ssthresh_ + 3 * mss;
  }
  void on_dup_ack_in_recovery(std::uint32_t mss, std::uint32_t cap) noexcept { grow(mss, cap); }
  void on_partial_ack(std::uint32_t n, std::uint32_t mss) noexcept { // as Reno
    cwnd_ = cwnd_ > n ? cwnd_ - n : 0;
    if (n >= mss)
      cwnd_ += mss;
    cwnd_ = std::max(cwnd_, mss);
  }
  void on_recovery_exit() noexcept { cwnd_ = ssthresh_; }
  void on_congestion_echo(std::uint32_t flight, std::uint32_t mss) noexcept { // 4.6
    cut(flight, mss);
    cwnd_ = ssthresh_;
  }
  void on_timeout(std::uint32_t flight, std::uint32_t mss) noexcept { // 4.8
    cut(flight, mss);
    cwnd_ = mss;
  }
  void on_mss_decrease(std::uint32_t from, std::uint32_t to) noexcept {
    auto scale = [&](std::uint32_t w) {
      return static_cast<std::uint32_t>(std::uint64_t{w} * to / from);
    };
    cwnd_ = std::max(scale(cwnd_), to);
    if (ssthresh_ != 0xffffffffu)
      ssthresh_ = std::max(scale(ssthresh_), 2 * to);
    w_max_ = scale(w_max_);
    epoch_ = no_epoch;
  }
  void on_idle(std::uint32_t restart_window) noexcept {
    cwnd_ = std::min(cwnd_, restart_window); // RFC 5681 4.1
    epoch_ = no_epoch;                       // 5.8: idle time is no growth time
  }
  [[nodiscard]] std::uint32_t window() const noexcept { return cwnd_; }
  [[nodiscard]] std::uint32_t ssthresh() const noexcept { return ssthresh_; }
  [[nodiscard]] std::uint32_t w_max() const noexcept { return w_max_; }

private:
  static constexpr time::instant no_epoch = time::instant::min();
  // 4.6, 4.7: W_max is the window at the cut, or (fast convergence) (1 + beta) / 2 of it
  // when below the last W_max; ssthresh is beta times the flight.
  void cut(std::uint32_t flight, std::uint32_t mss) noexcept {
    w_max_ = cwnd_ < w_max_ ? static_cast<std::uint32_t>(std::uint64_t{cwnd_} * 17 / 20) : cwnd_;
    ssthresh_ = std::max(static_cast<std::uint32_t>(std::uint64_t{flight} * 7 / 10), 2 * mss);
    epoch_ = no_epoch;
  }
  void grow(std::uint32_t inc, std::uint32_t cap) noexcept {
    if (cwnd_ < cap)
      cwnd_ = cap - cwnd_ < inc ? cap : cwnd_ + inc;
  }
  std::uint32_t cwnd_ = 0;
  std::uint32_t ssthresh_ = 0xffffffffu;
  std::uint32_t w_max_ = 0, origin_ = 0;
  std::int64_t k_ms_ = 0;
  std::uint64_t w_est_ = 0, est_acc_ = 0, ca_acc_ = 0;
  time::instant epoch_ = no_epoch;
};

} // namespace VTR_TCP_ABI
} // namespace vtr::tcp
