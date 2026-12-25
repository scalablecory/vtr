// steadiness<Longest>: how steady a clock is, from how far it was ahead at each of many
// readings, with a range that holds the true value 19 times in 20. It is the overlapping
// Allan deviation (`adev`, <vtr/stability/streaming.hpp>) over 1, 10, 100, ... readings, up to
// Longest of them, and it owns the past that it looks back on: about 16 bytes for each reading
// of the longest span, so an object is for a `static`.
//
// A missing reading is a hole. A difference that needs it is left out, three in each span,
// and no other. Without a hole, and for readings in whole picoseconds, the deviation is that
// of `adev`, to the bit; others are rounded to a picosecond.
//
// The range needs to know how the clock wanders, its kind of noise. The kind is found for each
// span from the readings a span apart, by their lag-1 autocorrelation (Riley and Greenhall
// 2004, as `identify_noise`), if there are 32 of them. In a shorter record it is the kind of
// which the record says least, so that the range is rather too wide. Counted, the range holds
// 19 times in 20 but for one case: 94.5% over the shortest span, for readings that jitter, 400
// of them.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/stability/confidence.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::stability {

namespace detail {

// An offset in picoseconds; nothing for one that is not finite or 53 days or more.
constexpr std::optional<std::int64_t> whole_picoseconds(timebase::offset off) noexcept {
  const double ps = off.ahead().ps();
  if (!(fmath::fabs(ps) < 0x1p62))
    return std::nullopt;
  return static_cast<std::int64_t>(ps < 0 ? ps - 0.5 : ps + 0.5);
}

// The lag-1 autocorrelation of a series that arrives one value at a time, with gaps.
class neighbours {
public:
  constexpr void add(double value) noexcept {
    if (count_ == 0)
      first_ = value;
    const double now = value - first_; // the common part would swamp the squares
    ++count_;
    sum_ += now;
    squares_ += now * now;
    if (joined_) {
      ++pairs_;
      pair_sum_ += last_ + now;
      products_ += last_ * now;
    }
    last_ = now;
    joined_ = true;
  }
  // The next value is no neighbour of the last one.
  constexpr void gap() noexcept { joined_ = false; }

  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] constexpr double correlation() const noexcept {
    const double n = static_cast<double>(count_), mean = sum_ / n;
    const double spread = squares_ - n * mean * mean;
    const double together =
        products_ - mean * pair_sum_ + static_cast<double>(pairs_) * mean * mean;
    return spread > 0 ? together / spread : 0.0;
  }

private:
  double first_ = 0, last_ = 0;
  double sum_ = 0, squares_ = 0;       // over all values
  double pair_sum_ = 0, products_ = 0; // over the pairs of neighbours
  std::uint64_t count_ = 0, pairs_ = 0;
  bool joined_ = false;
};

// Finds the kind of noise of a record of which each reading is one span after the last.
class kind_finder {
public:
  constexpr void add(std::int64_t ps) noexcept {
    if (have_ >= 1) {
      const double rate = static_cast<double>(ps - last_);
      rates_.add(rate);
      if (have_ >= 2)
        changes_.add(rate - rate_);
      rate_ = rate;
    }
    last_ = ps;
    have_ = have_ < 2 ? have_ + 1 : 2;
  }
  constexpr void hole() noexcept {
    have_ = 0;
    rates_.gap();
    changes_.gap();
  }
  // The exponent of its power law, 2 (jitter) to -2 (a rate that walks); nothing for fewer
  // than 32 readings.
  [[nodiscard]] constexpr std::optional<int> kind() const noexcept {
    if (rates_.count() < 31 || changes_.count() < 2)
      return std::nullopt;
    const auto folded = [](double r) { return r / (1 + r); };
    double order = 1 + folded(rates_.correlation());
    if (order >= 1.25)
      order = 2 + folded(changes_.correlation());
    // Two standard deviations of the estimate are given away: a kind of which the record says
    // more than of the true one would make the range too narrow.
    const double exponent = 2 - 2 * order - 4 / fmath::sqrt(static_cast<double>(rates_.count()));
    const int kind = static_cast<int>(exponent < 0 ? exponent - 0.5 : exponent + 0.5);
    return kind > 2 ? 2 : (kind < -2 ? -2 : kind);
  }

private:
  neighbours rates_, changes_; // first and second differences
  std::int64_t last_ = 0;
  double rate_ = 0;
  int have_ = 0; // readings since the last hole, 2 at most
};

} // namespace detail

// Has to be given: the time from one reading to the next.
struct steadiness_config {
  timebase::required<timebase::fine_duration> sample_every;

  // A picosecond or more, and less than a day.
  [[nodiscard]] constexpr bool valid() const noexcept {
    const double ps = (*sample_every).ps();
    return ps >= 1 && ps < 86'400e12;
  }
};

// How steady the clock is over one span.
struct steadiness_line {
  timebase::fine_duration span;
  double deviation = 0;     // the rate over one span and over the next differ by 1.4 times this
  double low = 0, high = 0; // the true value lies between them 19 times in 20
  std::uint64_t terms = 0;  // the differences that it is the mean of
};

// The lines of the spans for which there are readings enough, the shortest span first.
template <class Line, std::size_t Most>
class table_of {
public:
  [[nodiscard]] constexpr const Line* begin() const noexcept { return lines_.data(); }
  [[nodiscard]] constexpr const Line* end() const noexcept { return lines_.data() + size_; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
  constexpr const Line& operator[](std::size_t i) const noexcept {
    VTR_ASSERT(i < size_);
    return lines_[i];
  }
  constexpr void add(const Line& line) noexcept {
    VTR_ASSERT(size_ < Most);
    lines_[size_++] = line;
  }

private:
  std::array<Line, Most> lines_{};
  std::size_t size_ = 0;
};

// The record of one clock: see the head of this file. Longest: the longest span, in readings.
template <std::size_t Longest>
class steadiness {
  static_assert(Longest >= 1 && Longest <= (std::size_t{1} << 30));

  static constexpr std::size_t spans = [] {
    std::size_t count = 1;
    for (std::size_t m = Longest; m >= 10; m /= 10)
      ++count;
    return count;
  }();

public:
  using table_type = table_of<steadiness_line, spans>;

  // A configuration that is not valid() stops the program.
  constexpr explicit steadiness(const steadiness_config& config) noexcept
      : every_(static_cast<std::uint64_t>((*config.sample_every).ps() + 0.5)) {
    VTR_ASSERT(config.valid());
  }

  // How far the clock was ahead, one reading after the last. One that is not finite, or 53
  // days or more, is a hole.
  constexpr void add(timebase::offset off) noexcept {
    const auto ps = detail::whole_picoseconds(off);
    take(ps ? *ps : hole);
  }
  // This reading is missing.
  constexpr void skip() noexcept { take(hole); }

  // The readings, those that are missing among them; and how many are.
  [[nodiscard]] constexpr std::uint64_t count() const noexcept { return count_; }
  [[nodiscard]] constexpr std::uint64_t skipped() const noexcept { return skipped_; }

  // A line for each of 1, 10, 100, ... readings, as far as the record has them.
  [[nodiscard]] constexpr table_type table() const noexcept {
    table_type all;
    std::uint64_t m = 1;
    for (const auto& one : each_) {
      if (one.terms > 0)
        all.add(line(one, m));
      m *= 10;
    }
    return all;
  }

  // Forgets the record.
  constexpr void clear() noexcept {
    count_ = skipped_ = 0;
    each_ = {};
  }

private:
  static constexpr std::int64_t hole = INT64_MIN;
  struct over {
    wide::UInt<256> squares{}; // of the second differences, ps^2: 2^64 of them fit
    std::uint64_t terms = 0;
    detail::kind_finder finder;
  };

  // The reading j, one of the last 2 * Longest + 1. For kernels::adev.
  [[nodiscard]] constexpr std::int64_t x(std::uint64_t j) const noexcept {
    return ring_[static_cast<std::size_t>(j % ring_.size())];
  }
  struct view {
    const steadiness& of;
    [[nodiscard]] constexpr std::int64_t x(std::uint64_t j) const noexcept { return of.x(j); }
  };

  constexpr void take(std::int64_t ps) noexcept {
    const std::uint64_t now = count_++;
    ring_[static_cast<std::size_t>(now % ring_.size())] = ps;
    skipped_ += ps == hole;
    std::uint64_t m = 1;
    for (auto& one : each_) {
      if (now % m == 0) {
        if (ps == hole)
          one.finder.hole();
        else
          one.finder.add(ps);
      }
      if (now >= 2 * m && ps != hole && x(now - m) != hole && x(now - 2 * m) != hole) {
        one.squares =
            one.squares + wide::UInt<256>(wide::square(*kernels::adev::term(view{*this}, now, m)));
        ++one.terms;
      }
      m *= 10;
    }
  }

  [[nodiscard]] constexpr steadiness_line line(const over& one, std::uint64_t m) const noexcept {
    steadiness_line made{.span = timebase::ps(static_cast<double>(every_) * static_cast<double>(m)),
                         .terms = one.terms};
    const auto exact = kernels::adev::normalize(wide::Int<320>(wide::UInt<320>(one.squares)), m,
                                                every_, one.terms);
    if (!exact)
      return made; // not reached: 320 bits hold every denominator
    made.deviation = exact->sqrt_to_double();
    const std::size_t points = static_cast<std::size_t>(one.terms + 2 * m);
    const auto worth = [&](int kind) {
      return edf_greenhall(variance_kind::avar, points, static_cast<std::size_t>(m), kind);
    };
    double edf = 0;
    if (const auto kind = one.finder.kind()) {
      edf = worth(*kind);
    } else {
      edf = worth(-2);
      for (int other = -1; other <= 2; ++other)
        edf = worth(other) < edf ? worth(other) : edf;
    }
    const interval range =
        chi2_interval(made.deviation * made.deviation, edf < 1 ? 1.0 : edf, 0.05);
    made.low = fmath::sqrt(range.low);
    made.high = fmath::sqrt(range.high);
    return made;
  }

  std::uint64_t every_; // the time between two readings, ps
  std::uint64_t count_ = 0, skipped_ = 0;
  std::array<over, spans> each_{};
  std::array<std::int64_t, 2 * Longest + 1> ring_{}; // the last readings, ps, or `hole`
};

} // namespace vtr::stability
