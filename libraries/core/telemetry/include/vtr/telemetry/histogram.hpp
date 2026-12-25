// telemetry::histogram: how many of the things that were measured (a wait, a size) lie up to
// each of a few steps. It is written as counters of the text format (counters.hpp), so
// whatever reads those reads it. accumulate() adds the histograms of several cores:
//   <group>.up_to_<step> <how many were not more than the step>
//   <group>.count <how many there were>
//   <group>.sum <all of them added up>
// Each line includes the smaller ones, as in Prometheus. The unit is the program's: name it
// in the group (`popcorn.waited_seconds`). No allocation and no atomic: add() and report()
// on the core or thread that owns it.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/telemetry/counters.hpp>

namespace vtr::telemetry {

namespace detail {
// "up_to_" and the 20 digits of the largest step.
inline constexpr std::size_t max_step_name = 6 + 20;
// Writes the name of a step's line into `out` and returns it.
constexpr std::string_view step_name(std::uint64_t step, char (&out)[max_step_name]) noexcept {
  std::size_t n = 0;
  for (const char c : std::string_view("up_to_"))
    out[n++] = c;
  std::size_t digits = 1;
  for (std::uint64_t rest = step; rest >= 10; rest /= 10)
    ++digits;
  for (std::size_t at = n + digits; at > n; step /= 10)
    out[--at] = static_cast<char>('0' + step % 10);
  return {out, n + digits};
}
} // namespace detail

// `histogram<3> waited{30, 60, 300};`: three steps, each larger than the one before
// (asserted, as is that none is negative), and room for what is larger than all of them.
template <std::size_t Steps>
class histogram {
  static_assert(Steps > 0, "a histogram has at least one step");

public:
  template <std::integral... Step>
    requires(sizeof...(Step) == Steps)
  explicit constexpr histogram(Step... steps) noexcept
      : steps_{static_cast<std::uint64_t>(steps)...} {
    VTR_ASSERT((std::in_range<std::uint64_t>(steps) && ...));
    for (std::size_t i = 1; i < Steps; ++i)
      VTR_ASSERT(steps_[i - 1] < steps_[i]);
  }

  // Counts one measured value, an unsigned number as in a counter. A sum past 64 bits stays
  // at the largest.
  constexpr void add(count measured) noexcept {
    std::size_t at = 0;
    while (at < Steps && measured.value > steps_[at])
      ++at;
    ++counts_[at];
    if (__builtin_add_overflow(sum_, measured.value, &sum_))
      sum_ = ~std::uint64_t{0};
  }

  // Adds what another core or thread measured. Returns false, changing nothing, if the two
  // do not have the same steps.
  [[nodiscard]] friend constexpr bool accumulate(histogram& into, const histogram& from) noexcept {
    for (std::size_t i = 0; i < Steps; ++i)
      if (into.steps_[i] != from.steps_[i])
        return false;
    for (std::size_t i = 0; i <= Steps; ++i)
      into.counts_[i] += from.counts_[i];
    if (__builtin_add_overflow(into.sum_, from.sum_, &into.sum_))
      into.sum_ = ~std::uint64_t{0};
    return true;
  }

  // Gives the lines to an emitter, as a source of telemetry::report() does. Their names last
  // only for the call: an emitter that keeps the list is left with names that are gone.
  void report(auto&& emit, std::string_view group) const {
    char names[Steps][detail::max_step_name];
    metric lines[Steps + 2];
    std::uint64_t so_far = 0;
    for (std::size_t i = 0; i < Steps; ++i) {
      so_far += counts_[i];
      lines[i] = {detail::step_name(steps_[i], names[i]), so_far};
    }
    lines[Steps] = {"count", so_far + counts_[Steps]};
    lines[Steps + 1] = {"sum", sum_};
    emit(group, std::span<const metric>(lines));
  }

private:
  std::uint64_t steps_[Steps];
  std::uint64_t counts_[Steps + 1] = {}; // the last: larger than every step
  std::uint64_t sum_ = 0;
};
template <class... Step>
histogram(Step...) -> histogram<sizeof...(Step)>;

} // namespace vtr::telemetry
