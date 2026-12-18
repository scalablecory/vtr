// The NTP service's stability record with web::stability (decision 0116 item 6;
// <vtr/web/stability.hpp> declares the option and the JSON it fills): the disciplined
// clock's phase error, one actual slew per nominal poll interval (combined offset, in whole
// nanoseconds), in a ring of `ring` samples, with ADEV, MDEV and TDEV over
// `clock_stability::factors` octave averaging factors (`libraries/time/stability/`,
// streaming and exact). Monotonic arrival times must match the nominal system poll
// interval (tau0) within 1%; earlier burst or other-source updates are ignored. A missing
// interval, backwards time, step or poll change starts a fresh series. No measurement is
// repeated or interpolated. Estimates use nominal tau0 with this bounded timing tolerance.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/stability/history.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/stability.hpp>
#include <vtr/web_host/ntp_service.hpp>

namespace vtr::web_host {

// The record (the header comment). Neither copied nor moved: the history refers to its
// storage.
class clock_stability_record {
public:
  static constexpr std::size_t factors = web::clock_stability::factors;
  // Entries in the ring: a power of two at least MDEV's span at the largest factor (3m + 1).
  static constexpr std::size_t ring = 512;
  static_assert(3 * (std::uint64_t{1} << (factors - 1)) + 1 <= ring,
                "the ring holds MDEV's and TDEV's longest term");

  clock_stability_record() noexcept = default;
  clock_stability_record(const clock_stability_record&) = delete;
  clock_stability_record& operator=(const clock_stability_record&) = delete;

  // A slew: `offset_s`, the combined offset the discipline applied, measured at system poll
  // exponent `poll_log2` (log2 s, 0 to 17: RFC 5905's range). A new interval starts a
  // series; an offset that is not finite, or beyond a day, is not a phase sample and is
  // dropped. `now` is the measurement callback's monotonic executor time.
  void slewed(double offset_s, int poll_log2, time::instant now) noexcept {
    if (!(offset_s > -max_offset_s && offset_s < max_offset_s) || poll_log2 < 0 || poll_log2 > 17)
      return;
    if (history_.count() == 0 || poll_log2 != poll_log2_) {
      start(poll_log2);
    } else {
      const auto interval = time::seconds(std::int64_t{1} << poll_log2);
      const time::duration tolerance{interval.ns / 100};
      if (now < last_sample_) {
        start(poll_log2);
      } else {
        const auto elapsed = now - last_sample_;
        if (elapsed < interval - tolerance)
          return;
        if (elapsed > interval + tolerance)
          start(poll_log2);
      }
    }
    last_sample_ = now;
    const double ns = offset_s * 1e9;
    history_.push(static_cast<std::int64_t>(ns < 0 ? ns - 0.5 : ns + 0.5));
    adev_.update(history_);
    mdev_.update(history_);
    tdev_.update(history_);
  }
  // A step: the phase jumped, so the next slew starts a series.
  void stepped() noexcept { history_.clear(); }

  // The record as /stability answers it.
  void fill(web::clock_stability& out) const noexcept {
    out.series = series_;
    out.samples = history_.count();
    if (history_.count() == 0)
      return;
    const double tau0 = static_cast<double>(std::uint64_t{1} << poll_log2_);
    out.tau0_s = tau0;
    for (std::size_t i = 0; i < factors; ++i) {
      web::stability_point point;
      point.tau_s = tau0 * static_cast<double>(adev_.m(i));
      point.terms = adev_.terms(i);
      if (const auto d = adev_.deviation(i))
        point.adev = *d;
      if (const auto d = mdev_.deviation(i))
        point.mdev = *d;
      if (const auto d = tdev_.deviation(i))
        point.tdev_s = *d / 1e9;
      (void)out.points.push_back(point); // factors rows: the capacity
    }
  }

private:
  using adev_type = stability::adev<factors>;
  using mdev_type = stability::mdev<factors>;
  using tdev_type = stability::tdev<factors>;
  static constexpr double max_offset_s = 86400.0;

  // A new series at `poll_log2`: tau0 in nanoseconds, the phase unit.
  void start(int poll_log2) noexcept {
    history_.clear();
    poll_log2_ = poll_log2;
    const std::uint64_t tau0_ns = (std::uint64_t{1} << poll_log2) * 1'000'000'000u;
    adev_ = adev_type(stability::octaves<factors>(), tau0_ns);
    mdev_ = mdev_type(stability::octaves<factors>(), tau0_ns);
    tdev_ = tdev_type(stability::octaves<factors>(), tau0_ns);
    ++series_;
  }

  std::array<stability::history<1>::entry, ring> storage_{};
  stability::history<1> history_{std::span(storage_)};
  adev_type adev_{stability::octaves<factors>(), 1};
  mdev_type mdev_{stability::octaves<factors>(), 1};
  tdev_type tdev_{stability::octaves<factors>(), 1};
  int poll_log2_ = 0;        // the current series' poll exponent (tau0 = 2^poll_log2_ s)
  std::uint64_t series_ = 0; // series started
  time::instant last_sample_{};
};

// With web::stability the NTP service's record is this one (ntp_service.hpp).
template <>
struct stability_record_for<true> {
  using type = clock_stability_record;
};

} // namespace vtr::web_host
