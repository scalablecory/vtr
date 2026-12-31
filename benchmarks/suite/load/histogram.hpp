// How long the requests of a run took: counts in steps of under 1 %, from a nanosecond to 100
// seconds, in a fixed 32 KiB. Two add up to the histogram of both, so each thread has its own.
//
// It also holds waits that had not ended when the run did. Of such a one is known only that it
// took at least so long, and a percentile that reaches the first of them says "at least".
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/time/time.hpp>

namespace load {

namespace detail {

// Each power of two is cut into this many steps; below twice as many, each nanosecond is one.
inline constexpr std::uint32_t step_bits = 7;
inline constexpr std::size_t steps_each = std::size_t{1} << step_bits;

constexpr std::size_t step_of(vtr::time::duration time) noexcept {
  const auto ns = static_cast<std::uint64_t>(std::max<std::int64_t>(time.ns, 0));
  const auto width = static_cast<std::uint32_t>(std::bit_width(ns));
  if (width <= step_bits + 1)
    return static_cast<std::size_t>(ns);
  const std::uint32_t shift = width - (step_bits + 1);
  return shift * steps_each + static_cast<std::size_t>(ns >> shift);
}
// The last nanosecond of a step.
constexpr vtr::time::duration end_of(std::size_t step) noexcept {
  if (step < 2 * steps_each)
    return {static_cast<std::int64_t>(step)};
  const std::size_t shift = step / steps_each - 1;
  const std::uint64_t first = step % steps_each + steps_each;
  return {static_cast<std::int64_t>(((first + 1) << shift) - 1)};
}

} // namespace detail

class histogram {
public:
  // What is longer is counted as "at least this".
  static constexpr vtr::time::duration longest = vtr::time::seconds(100);

  // A time read off it, and whether the true one may be longer; or shorter, which a histogram does
  // not know by itself (tally.hpp's of_the_server).
  struct reading {
    vtr::time::duration time{};
    bool at_least = false;
    bool at_most = false;
  };

  // A request that took this long. A negative time counts as none.
  void add(vtr::time::duration took) noexcept {
    if (took > longest)
      return add_unfinished(took);
    count_in(detail::step_of(took), took);
  }
  // One that had waited this long and was not finished.
  void add_unfinished(vtr::time::duration so_far) noexcept {
    const std::size_t step = detail::step_of(std::min(so_far, longest));
    count_in(step, so_far);
    first_unfinished_ = std::min(first_unfinished_, step);
  }
  void add(const histogram& other) noexcept {
    for (std::size_t i = 0; i < steps; ++i)
      counts_[i] += other.counts_[i];
    total_ += other.total_;
    most_ = std::max(most_, other.most_);
    first_unfinished_ = std::min(first_unfinished_, other.first_unfinished_);
  }

  [[nodiscard]] std::uint64_t count() const noexcept { return total_; }

  // The time within which `per_mille` of 1,000 requests were finished (500 is P50): of all times
  // in order the one at that place, rounded up to its step's end. Nothing added: no time.
  [[nodiscard]] reading within(std::uint32_t per_mille) const noexcept {
    if (total_ == 0)
      return {};
    // In two parts, so that no count overflows. The place is rounded up, and at least the first.
    const std::uint64_t place = std::max<std::uint64_t>(
        1, total_ / 1000 * per_mille + (total_ % 1000 * per_mille + 999) / 1000);
    std::size_t step = 0;
    for (std::uint64_t seen = counts_[0]; seen < place && step + 1 < steps;)
      seen += counts_[++step];
    return {std::min(detail::end_of(step), most_), step >= first_unfinished_};
  }
  // The longest, exactly.
  [[nodiscard]] reading most() const noexcept { return {most_, first_unfinished_ != steps}; }

  // Calls `take(last time of the step, how many)` for each step that has some, the shortest first:
  // with most() and unfinished_from() that is all there is to know.
  template <class Take>
  void each_step(Take&& take) const {
    for (std::size_t i = 0; i < steps; ++i)
      if (counts_[i] != 0)
        take(detail::end_of(i), counts_[i]);
  }
  // The last time of the first step that holds an unfinished one: percentiles from there on are
  // "at least". Nothing when all were finished.
  [[nodiscard]] std::optional<vtr::time::duration> unfinished_from() const noexcept {
    if (first_unfinished_ == steps)
      return std::nullopt;
    return detail::end_of(first_unfinished_);
  }

private:
  static constexpr std::size_t steps = detail::step_of(longest) + 1;

  void count_in(std::size_t step, vtr::time::duration took) noexcept {
    ++counts_[step];
    ++total_;
    most_ = std::max(most_, took);
  }

  std::array<std::uint64_t, steps> counts_{};
  std::uint64_t total_ = 0;
  vtr::time::duration most_{};
  std::size_t first_unfinished_ = steps; // the lowest step with an unfinished one; steps: none
};

} // namespace load
