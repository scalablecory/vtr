// outliers<Window>: throws out readings that cannot be, by how the readings themselves
// behave. A Hampel filter over doubles that owns its window: a reading is thrown out when it
// is more than `sigmas` standard deviations from the median of the last Window readings; the
// deviation is estimated by their median absolute deviation (MAD), times 1.4826 (Hampel 1974).
// Up to half of the window can be nonsense, less one, and the median is still a real reading.
//
// Every finite reading goes into the window, the one thrown out too: a level that moved is
// believed after half a window. A NaN or an infinity is thrown out, counted and not kept. The
// integer form with exact arithmetic is in <vtr/robust/rolling.hpp>.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/sqrt.hpp>

namespace vtr::robust {

// What counts as an outlier. Both have to be given.
struct outlier_config {
  double sigmas = 0; // standard deviations from the median that are still believed; 10 refuses
                     // only what is far out, 3 many good readings too
  double step = 0;   // the smallest change that the sensor shows, in the readings' unit: the
                     // deviation is never taken as less, as in a window of equal readings

  // Both are finite and more than zero.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return sigmas > 0 && step > 0 && fmath::isfinite(sigmas) && fmath::isfinite(step);
  }
};

// The last Window readings, 16 bytes for each, and the test of the next one against them.
template <std::size_t Window>
class outliers {
  static_assert(Window >= 3, "outliers: two readings do not say which one is wrong");

public:
  // A configuration that is not valid() stops the program.
  constexpr explicit outliers(const outlier_config& config) noexcept : config_(config) {
    VTR_ASSERT(config.valid());
  }

  // Is this reading one that cannot be? Takes O(Window) steps. The first three readings that
  // are numbers are never thrown out, as there is too little to compare them with.
  [[nodiscard]] constexpr bool add(double reading) noexcept {
    if (!fmath::isfinite(reading)) {
      ++not_numbers_;
      return true;
    }
    const bool odd = size_ >= 3 && fmath::fabs(reading - median()) > config_.sigmas * deviation();
    push(reading);
    return odd;
  }

  // The median of the window. Not before the first reading.
  [[nodiscard]] constexpr double median() const noexcept {
    VTR_ASSERT(size_ > 0);
    return middle(size_, [this](std::size_t k) { return sorted_[k]; });
  }
  // The standard deviation that the test uses, the step or more. Not before the first reading.
  [[nodiscard]] constexpr double deviation() const noexcept {
    const double sigma = 1.4826 * mad();
    return sigma > config_.step ? sigma : config_.step;
  }

  // Are there Window readings? Before that good readings are thrown out more often.
  [[nodiscard]] constexpr bool full() const noexcept { return size_ == Window; }
  // The NaNs and infinities since the start or the last clear().
  [[nodiscard]] constexpr std::uint64_t not_numbers() const noexcept { return not_numbers_; }
  // Forgets all readings, for another sensor or after a long pause.
  constexpr void clear() noexcept {
    size_ = oldest_ = 0;
    not_numbers_ = 0;
  }

private:
  // The median of `count` values of which at(k) is the k-th smallest.
  template <class At>
  static constexpr double middle(std::size_t count, At at) noexcept {
    const double upper = at(count / 2);
    return count % 2 != 0 ? upper : at(count / 2 - 1) / 2 + upper / 2;
  }

  // The median distance from the median. The distances grow to both sides of the median in
  // sorted_, so the two runs are merged up to the middle one.
  constexpr double mad() const noexcept {
    const double center = median();
    std::size_t below = size_ / 2, above = size_ / 2; // the next to take: below - 1, above
    double last = 0, before = 0;
    for (std::size_t taken = 0; taken <= size_ / 2; ++taken) {
      before = last;
      if (above == size_ || (below > 0 && center - sorted_[below - 1] < sorted_[above] - center)) {
        --below;
        last = center - sorted_[below];
      } else {
        last = sorted_[above] - center;
        ++above;
      }
    }
    return size_ % 2 != 0 ? last : before / 2 + last / 2;
  }

  constexpr void push(double reading) noexcept {
    if (size_ == Window) {
      std::size_t at = 0;
      while (sorted_[at] != by_time_[oldest_])
        ++at;
      for (; at + 1 < size_; ++at)
        sorted_[at] = sorted_[at + 1];
      --size_;
    }
    by_time_[oldest_] = reading; // while it fills, oldest_ is the first free place
    oldest_ = oldest_ + 1 == Window ? 0 : oldest_ + 1;
    std::size_t at = size_;
    for (; at > 0 && sorted_[at - 1] > reading; --at)
      sorted_[at] = sorted_[at - 1];
    sorted_[at] = reading;
    ++size_;
  }

  outlier_config config_;
  std::array<double, Window> by_time_{}; // a ring
  std::array<double, Window> sorted_{};  // the same readings, by size
  std::size_t size_ = 0;                 // readings in both
  std::size_t oldest_ = 0;               // where the next one goes in by_time_
  std::uint64_t not_numbers_ = 0;
};

} // namespace vtr::robust
