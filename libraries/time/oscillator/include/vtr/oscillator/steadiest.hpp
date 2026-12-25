// steadiest: which of several oscillators runs steadiest now, by their offsets against the
// same reference, one reading each second.
//
//   static oscillator::steadiest<2> best({.over = timebase::s(16)});
//   const auto use = best.add({first, second});  // nothing, 0 or 1; each second
//
// It compares the Allan deviations of the last 1024 readings over the span asked for, and
// changes its mind only for one that is clearly better. For more than one span, or other
// statistics, there are `pps_statistics` and `selector` (statistics.hpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>
#include <vtr/oscillator/statistics.hpp>
#include <vtr/stability/history.hpp>
#include <vtr/stability/windowed.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::oscillator {

// Over what span to be steady, and when to change.
struct steadiest_config {
  // The span to be steady over: whole seconds, 1 to 511.
  timebase::required<timebase::fine_duration> over;
  // Another one is chosen when it is so many times better.
  double margin = 1.2;

  [[nodiscard]] constexpr bool valid() const noexcept {
    const double seconds = (*over).seconds();
    return seconds >= 1 && seconds <= 511 &&
           seconds == static_cast<double>(static_cast<int>(seconds)) && margin >= 1 &&
           fmath::isfinite(margin);
  }
};

// Chooses among `Count` oscillators. 16 KB for each: an object for a `static`.
template <std::size_t Count>
class steadiest {
public:
  // One reading of all: how far each was ahead, or nothing for one that was not read.
  using readings = std::array<std::optional<timebase::offset>, Count>;

  // It stops the program with a configuration that is not valid().
  explicit steadiest(const steadiest_config& config) noexcept
      : each_(all_of(seconds_of(config), std::make_index_sequence<Count>{})),
        choice_(config.margin) {}
  steadiest(const steadiest&) = delete; // the records point into this object
  steadiest& operator=(const steadiest&) = delete;

  // Takes this second's readings, and gives the one to use by its place among them: the one
  // of before, unless another is `margin` times better. Nothing, as long as no oscillator has
  // twice the span and 30 seconds without a hole. A reading that is missing, no number or 53
  // days or more is a hole, and starts that oscillator's record again.
  std::optional<std::size_t> add(const readings& seen) noexcept {
    std::array<const one*, Count> all{};
    for (std::size_t i = 0; i < Count; ++i) {
      each_[i].add(seen[i]);
      all[i] = &each_[i];
    }
    const int best = choice_.choose(all, 0);
    if (best < 0)
      return std::nullopt;
    return static_cast<std::size_t>(best);
  }

  // How steady one is now: the Allan deviation over the span; nothing without 30 terms.
  [[nodiscard]] std::optional<double> deviation(std::size_t which) const noexcept {
    VTR_ASSERT(which < Count);
    const auto found = each_[which].adev(0);
    if (each_[which].terms(0) < 30 || !found)
      return std::nullopt;
    return *found;
  }

private:
  static constexpr std::uint64_t window = 1024;

  // One oscillator's record and its statistic, as `selector` reads it.
  struct one {
    using history = stability::history<0>;
    std::array<history::entry, 2048> ring{};
    history record{std::span(ring)};
    stability::windowed_adev<1> deviations;

    explicit one(std::uint64_t over) noexcept : deviations({over}, ps_per_second, window) {}
    one(const one&) = delete;
    one& operator=(const one&) = delete;

    void add(const std::optional<timebase::offset>& off) noexcept {
      const double ps = off ? off->ahead().ps() : 0x1p62;
      if (!(fmath::fabs(ps) < 0x1p62)) {
        record.clear();
        deviations.reset(record);
        return;
      }
      record.push(static_cast<std::int64_t>(ps < 0 ? ps - 0.5 : ps + 0.5));
      deviations.update(record);
    }
    [[nodiscard]] std::uint64_t terms(std::size_t i) const noexcept { return deviations.terms(i); }
    [[nodiscard]] stability::result<double> adev(std::size_t i) const noexcept {
      return deviations.deviation(i);
    }
  };

  static std::uint64_t seconds_of(const steadiest_config& config) noexcept {
    VTR_ASSERT(config.valid());
    return static_cast<std::uint64_t>((*config.over).seconds());
  }
  template <std::size_t... I>
  static std::array<one, Count> all_of(std::uint64_t over, std::index_sequence<I...>) noexcept {
    return {{((void)I, one(over))...}};
  }

  std::array<one, Count> each_;
  selector choice_;
};

} // namespace vtr::oscillator
