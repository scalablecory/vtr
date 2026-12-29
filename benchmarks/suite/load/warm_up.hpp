// When a server has warmed up. A program that compiles its code while it runs (.NET, Java) is
// several times as slow in its first seconds, and becomes faster in steps; others fill their
// caches. So the load goes on while its last seconds still differ from those before, for any
// server. A climb that takes minutes, with quiet stretches in it, can end it too soon:
// ../warming.py looks at longer pieces for the suite.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/time/time.hpp>

namespace load {

// What one thread of the load has seen so far, for another thread that looks now and then.
struct alignas(64) pulse {
  std::atomic<std::uint64_t> answers{0};
  std::atomic<std::int64_t> waited_ns{0}; // the times of all these requests together

  // For the one thread that writes.
  void beat(vtr::time::duration waited) noexcept {
    answers.store(answers.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    waited_ns.store(waited_ns.load(std::memory_order_relaxed) + waited.ns,
                    std::memory_order_relaxed);
  }
};

// How the warm-up went.
struct warmth {
  std::uint32_t seconds = 0; // none: there was no warm-up
  bool steady = true;
  vtr::time::duration mean{}; // of a request's time, in its last second
  double a_second = 0;        // requests that ended, in its last seconds
};

// How many seconds of a run are not measured, since its connections are new: 2, or twice what an
// answer takes, for the first ones to come. Never more than the warm-up's least time, so none
// without a warm-up.
[[nodiscard]] inline std::uint32_t settles(const warmth& before, std::uint32_t least) noexcept {
  const std::int64_t twice = 2 * before.mean.ns / 1'000'000'000 + 1;
  return static_cast<std::uint32_t>(
      std::min<std::int64_t>(least, std::max<std::int64_t>(2, twice)));
}

// Judges the seconds of a warm-up. The server is steady when the last ones agree with as many
// before them, in the answers and in their mean time: to `may_differ`, or as well as seconds that
// vary by themselves can.
class warm_up {
public:
  static constexpr double may_differ = 0.05;

  // At least `least` seconds, which are more than 0, and at most four times as many.
  explicit warm_up(std::uint32_t least)
      : window_(std::max(1U, least / 3)), least_(std::max(least, 2 * window_)), most_(4 * least_) {}

  // A second is over, in which so many answers came whose times are so long together.
  void second(std::uint64_t answers, std::int64_t waited_ns) {
    const auto count = static_cast<double>(answers);
    answers_.push_back(count);
    times_.push_back(answers == 0 ? 0 : static_cast<double>(waited_ns) / count);
  }
  [[nodiscard]] warmth so_far() const {
    return {static_cast<std::uint32_t>(times_.size()),
            times_.size() >= 2 * std::size_t{window_} && agree(answers_) && agree(times_),
            {times_.empty() ? 0 : static_cast<std::int64_t>(times_.back())},
            times_.size() < window_ ? 0 : of(answers_, 0).mean};
  }
  [[nodiscard]] bool over() const {
    return times_.size() >= most_ || (times_.size() >= least_ && so_far().steady);
  }

private:
  struct spread {
    double mean = 0;
    double error = 0; // of the mean, squared
  };
  // Of the window that ends `back` seconds before the end.
  [[nodiscard]] spread of(const std::vector<double>& each, std::size_t back) const {
    const auto end = each.end() - static_cast<std::ptrdiff_t>(back);
    const auto begin = end - static_cast<std::ptrdiff_t>(window_);
    const double count = window_;
    spread out;
    for (auto one = begin; one != end; ++one)
      out.mean += *one / count;
    if (window_ > 1)
      for (auto one = begin; one != end; ++one)
        out.error += (*one - out.mean) * (*one - out.mean) / (count * (count - 1));
    return out;
  }
  [[nodiscard]] bool agree(const std::vector<double>& each) const {
    const spread last = of(each, 0);
    const spread before = of(each, window_);
    const double apart = std::abs(last.mean - before.mean);
    // What varies by itself does so in both windows. A server that became faster at once varies in
    // the one in which it did, so the quieter of the two says what is chance.
    return apart <= may_differ * before.mean ||
           apart <= 2 * std::sqrt(2 * std::min(last.error, before.error));
  }

  std::uint32_t window_, least_, most_;
  std::vector<double> answers_, times_; // of each second; its mean time in nanoseconds
};

} // namespace load
