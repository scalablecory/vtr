// Loss recovery building blocks (RFC 9002): the RTT estimator (5), the loss detection
// constants (6.1) and the probe timeout (6.2), and the NewReno congestion controller (7,
// Appendix B). The connection keeps the sent packets and runs the detection; these keep
// the numbers, so each can be tested alone.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/time/time.hpp>

namespace vtr::quic {

using time::duration;
using time::instant;

inline constexpr std::uint64_t packet_threshold = 3;           // kPacketThreshold
inline constexpr duration granularity = time::milliseconds(1); // kGranularity
inline constexpr duration initial_rtt = time::milliseconds(333);
inline constexpr std::uint32_t persistent_congestion_threshold = 3;

class rtt_estimator {
public:
  // A sample (5.3): `latest` from the largest newly acknowledged ack-eliciting packet,
  // `ack_delay` as the peer reported it (decoded), limited by `max_ack_delay` once the
  // handshake is confirmed.
  void update(duration latest, duration ack_delay, duration max_ack_delay, bool handshake_confirmed,
              instant now) noexcept;
  // Discards the samples (a new path, RFC 9000 9.4).
  void reset() noexcept { *this = rtt_estimator{}; }

  [[nodiscard]] bool has_sample() const noexcept { return has_sample_; }
  [[nodiscard]] instant first_sample() const noexcept { return first_sample_; }
  [[nodiscard]] duration latest() const noexcept { return latest_; }
  [[nodiscard]] duration min() const noexcept { return min_; }
  [[nodiscard]] duration smoothed() const noexcept { return smoothed_; }
  [[nodiscard]] duration variance() const noexcept { return var_; }
  // smoothed + max(4 * rttvar, kGranularity) (6.2.1), without max_ack_delay or backoff.
  [[nodiscard]] duration pto_base() const noexcept;
  // kTimeThreshold * max(latest, smoothed), at least kGranularity (6.1.2).
  [[nodiscard]] duration loss_delay() const noexcept;

private:
  duration latest_ = duration::zero();
  duration min_ = duration::zero();
  duration smoothed_ = initial_rtt;
  duration var_ = initial_rtt / 2;
  instant first_sample_{};
  bool has_sample_ = false;
};

// NewReno (RFC 9002 7.3, B). Windows are bytes and saturate rather than wrap.
class new_reno {
public:
  explicit new_reno(std::size_t max_datagram = 1200) noexcept { reset(max_datagram); }
  void reset(std::size_t max_datagram) noexcept;
  // Datagrams of another size from now on. The window stays as many bytes (RFC 8899 3); its steps
  // and its minimum follow.
  void set_datagram(std::size_t octets) noexcept { mds_ = octets; }

  [[nodiscard]] std::uint64_t window() const noexcept { return cwnd_; }
  [[nodiscard]] std::uint64_t ssthresh() const noexcept { return ssthresh_; }
  [[nodiscard]] std::uint64_t in_flight() const noexcept { return in_flight_; }
  [[nodiscard]] std::uint64_t available() const noexcept {
    return cwnd_ > in_flight_ ? cwnd_ - in_flight_ : 0;
  }
  [[nodiscard]] bool in_recovery(instant sent) const noexcept {
    return has_recovery_ && sent <= recovery_start_;
  }
  [[nodiscard]] std::uint64_t minimum_window() const noexcept { return 2 * mds_; }

  void on_sent(std::size_t bytes) noexcept { in_flight_ += bytes; }
  // A packet in flight left the network without a loss: acknowledged, or discarded with
  // its keys (`acked` false: no window growth).
  void on_acked(std::size_t bytes, instant sent, bool app_limited) noexcept;
  void on_discarded(std::size_t bytes) noexcept;
  void on_lost(std::size_t bytes) noexcept { on_discarded(bytes); }
  // A congestion event for a loss of a packet sent at `sent`, detected at `now`.
  void on_congestion_event(instant sent, instant now) noexcept;
  void on_persistent_congestion() noexcept;

private:
  std::size_t mds_ = 1200;
  std::uint64_t cwnd_ = 0;
  std::uint64_t ssthresh_ = ~std::uint64_t{0};
  std::uint64_t in_flight_ = 0;
  std::uint64_t ca_acked_ = 0; // bytes acknowledged towards the next CA increase (RFC 3465)
  instant recovery_start_{};
  bool has_recovery_ = false;
};

} // namespace vtr::quic
