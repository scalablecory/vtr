// Stability of one oscillator against a PPS reference, over a sliding window: the phase
// of each pulse as the oscillator's counter saw it (oscillator minus reference, integer
// picoseconds, one sample per pulse) feeds windowed ADEV, MDEV, TDEV and TIE rms at K
// octave-spaced averaging times (1, 2, 4, ... pulses), exact (stability/windowed.hpp).
//
// The estimators need evenly spaced samples. A missing pulse (a dropout) is not invented:
// the window starts again after it (`gaps()` counts them), so an estimate never mixes the
// two sides of a gap; it is reported again once the window refills.
//
// Each statistic is exported through telemetry with stability::deviation_report (adev,
// mdev in 1e-18 units; tdev, tie in picoseconds); `reports` builds the four.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include <vtr/stability/history.hpp>
#include <vtr/stability/telemetry.hpp>
#include <vtr/stability/windowed.hpp>

namespace vtr::oscillator {

inline constexpr std::uint64_t ps_per_second = 1'000'000'000'000;

// K averaging factors (2^0 to 2^(K-1) pulses), a window of `Window` samples; the history
// holds the next power of two above Window + 3 * 2^(K-1) + 1 samples.
template <std::size_t K, std::uint64_t Window>
class pps_statistics {
  static constexpr std::uint64_t need = Window + 3 * (std::uint64_t{1} << (K - 1)) + 1;
  static constexpr std::size_t capacity = [] {
    std::size_t c = 2;
    while (c < need)
      c *= 2;
    return c;
  }();

public:
  using history_type = stability::history<1>;

  pps_statistics() noexcept
      : h_(std::span(ring_)), adev_(stability::octaves<K>(), ps_per_second, Window),
        mdev_(stability::octaves<K>(), ps_per_second, Window),
        tdev_(stability::octaves<K>(), 1, Window), tie_(stability::octaves<K>(), 1, Window) {}
  pps_statistics(const pps_statistics&) = delete; // the history points into this object
  pps_statistics& operator=(const pps_statistics&) = delete;

  // The phase (ps) at the next pulse.
  void push(std::int64_t phase_ps) noexcept {
    h_.push(phase_ps);
    adev_.update(h_);
    mdev_.update(h_);
    tdev_.update(h_);
    tie_.update(h_);
  }
  // A pulse that did not come: the windows start again at the next one.
  void gap() noexcept {
    ++gaps_;
    h_.clear();
    adev_.reset(h_);
    mdev_.reset(h_);
    tdev_.reset(h_);
    tie_.reset(h_);
  }

  static constexpr std::size_t factors = K;
  [[nodiscard]] static constexpr std::uint64_t m(std::size_t i) noexcept {
    return std::uint64_t{1} << i;
  }
  // Deviations as doubles (adev, mdev dimensionless; tdev, tie in seconds); nullopt-like
  // stability::result errors while a factor has no term in the window.
  [[nodiscard]] stability::result<double> adev(std::size_t i) const noexcept {
    return adev_.deviation(i);
  }
  [[nodiscard]] stability::result<double> mdev(std::size_t i) const noexcept {
    return mdev_.deviation(i);
  }
  [[nodiscard]] stability::result<double> tdev(std::size_t i) const noexcept {
    return tdev_.deviation(i).transform([](double v) { return v * 1e-12; });
  }
  [[nodiscard]] stability::result<double> tie(std::size_t i) const noexcept {
    return tie_.deviation(i).transform([](double v) { return v * 1e-12; });
  }
  [[nodiscard]] std::uint64_t terms(std::size_t i) const noexcept { return adev_.terms(i); }
  [[nodiscard]] std::uint64_t gaps() const noexcept { return gaps_; }

  using adev_type = stability::windowed_adev<K>;
  using mdev_type = stability::windowed_mdev<K>;
  using tdev_type = stability::windowed_tdev<K>;
  using tie_type = stability::windowed_tie_rms<K>;
  [[nodiscard]] const adev_type& adev_estimator() const noexcept { return adev_; }
  [[nodiscard]] const mdev_type& mdev_estimator() const noexcept { return mdev_; }
  [[nodiscard]] const tdev_type& tdev_estimator() const noexcept { return tdev_; }
  [[nodiscard]] const tie_type& tie_estimator() const noexcept { return tie_; }

private:
  std::array<history_type::entry, capacity> ring_{};
  history_type h_;
  adev_type adev_;
  mdev_type mdev_;
  tdev_type tdev_;
  tie_type tie_;
  std::uint64_t gaps_ = 0;
};

// The four telemetry groups of one oscillator's statistics (group = its name).
template <class Stats>
struct reports {
  reports(std::string_view group, const Stats& s) noexcept
      : adev(group, "adev", s.adev_estimator(), 1'000'000'000'000'000'000ull),
        mdev(group, "mdev", s.mdev_estimator(), 1'000'000'000'000'000'000ull),
        tdev(group, "tdev_ps", s.tdev_estimator(), 1),
        tie(group, "tie_ps", s.tie_estimator(), 1) {}
  stability::deviation_report<typename Stats::adev_type> adev;
  stability::deviation_report<typename Stats::mdev_type> mdev;
  stability::deviation_report<typename Stats::tdev_type> tdev;
  stability::deviation_report<typename Stats::tie_type> tie;
};

// The best of several oscillators at one averaging time: the least ADEV at factor i
// among those with at least `min_terms` terms in their windows. The current choice is
// kept unless another is better by more than `margin` (a ratio of deviations), so two
// oscillators of nearly equal stability do not alternate.
class selector {
public:
  constexpr explicit selector(double margin = 1.2, std::uint64_t min_terms = 30) noexcept
      : margin_(margin), min_terms_(min_terms) {}

  // stats: pointers to the oscillators' statistics (all of one type); returns the index
  // chosen, or -1 when none has an estimate.
  template <class Stats, std::size_t M>
  int choose(const std::array<const Stats*, M>& stats, std::size_t i) noexcept {
    int best = -1;
    double best_dev = 0.0;
    double current_dev = -1.0;
    for (std::size_t k = 0; k < M; ++k) {
      if (stats[k] == nullptr || stats[k]->terms(i) < min_terms_)
        continue;
      const auto d = stats[k]->adev(i);
      if (!d)
        continue;
      if (static_cast<int>(k) == current_)
        current_dev = *d;
      if (best < 0 || *d < best_dev) {
        best = static_cast<int>(k);
        best_dev = *d;
      }
    }
    if (best < 0)
      return current_ = -1;
    if (current_ >= 0 && current_dev >= 0 && best != current_ && current_dev <= best_dev * margin_)
      return current_; // not better by the margin: stay
    if (best != current_)
      ++switches_;
    return current_ = best;
  }
  [[nodiscard]] constexpr int current() const noexcept { return current_; }
  [[nodiscard]] constexpr std::uint64_t switches() const noexcept { return switches_; }

private:
  double margin_;
  std::uint64_t min_terms_;
  int current_ = -1;
  std::uint64_t switches_ = 0;
};

} // namespace vtr::oscillator
