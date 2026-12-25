// left_alone<Longest, Learn>: how far a clock would have been off if its reference had been
// lost, tried at every reading of a record made while it was not. Each time the clock learns
// its rate from the last Learn readings and goes on at that rate alone; it is looked at after
// the times that the configuration names, the longest of them Longest readings.
//
// It is `holdover` (<vtr/stability/holdover.hpp>) with the past that it looks back on: 40 bytes
// for each reading of Longest and Learn together, to the next power of two, so an object is for
// a `static`. A loss is not tried where a reading is missing among those that the clock learns
// from, or at the end.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

#include <vtr/core/panic.hpp>
#include <vtr/stability/history.hpp>
#include <vtr/stability/holdover.hpp>
#include <vtr/stability/steadiness.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::stability {

// How far the clock was off after one time alone.
struct left_alone_line {
  timebase::fine_duration span;
  timebase::fine_duration typical; // the root of the mean square
  timebase::fine_duration worst;
  std::uint64_t tried = 0; // the losses that these are over
};

// The record of one clock: see the head of this file. Both numbers count readings.
template <std::size_t Longest, std::size_t Learn>
class left_alone {
  static_assert(Longest >= 1 && Learn >= 2 && Longest + Learn <= (std::size_t{1} << 30));

public:
  static constexpr std::size_t most = 8; // times alone

  // Both have to be given.
  struct config {
    timebase::required<timebase::fine_duration> sample_every; // from one reading to the next
    // The times alone. They have to be known before the first reading: at each one the clock
    // is compared with what it learned that long ago.
    std::array<timebase::fine_duration, most> after{};

    // `sample_every` is as for `steadiness`; there is a time, and each is one reading or more
    // and no more than Longest.
    [[nodiscard]] constexpr bool valid() const noexcept {
      if (!steadiness_config{.sample_every = sample_every}.valid() || !(after[0].seconds() > 0))
        return false;
      for (const auto& time : after) {
        const double readings = time.seconds() / (*sample_every).seconds();
        if (time.seconds() != 0 &&
            !(readings >= 0.5 && readings < static_cast<double>(Longest) + 0.5))
          return false;
      }
      return true;
    }
  };
  using table_type = table_of<left_alone_line, most>;

  // A configuration that is not valid() stops the program.
  explicit left_alone(const config& given) noexcept
      : every_(given.sample_every), record_(entries_), loss_(Learn, in_readings(given)) {
    VTR_ASSERT(given.valid());
  }
  left_alone(const left_alone&) = delete; // record_ points into it
  left_alone& operator=(const left_alone&) = delete;

  // How far the clock was ahead, one reading after the last. One that is not finite, or 53
  // days or more, is missing.
  void add(timebase::offset off) noexcept {
    const auto ps = detail::whole_picoseconds(off);
    take(ps ? *ps : 0, ps.has_value());
  }
  // This reading is missing.
  void skip() noexcept { take(0, false); }

  // The readings, those that are missing among them; and how many are.
  [[nodiscard]] std::uint64_t count() const noexcept { return record_.count(); }
  [[nodiscard]] std::uint64_t skipped() const noexcept { return skipped_; }

  // A line for each time alone that was tried, in the order in which they were given.
  [[nodiscard]] table_type table() const noexcept {
    table_type all;
    for (std::size_t i = 0; i < most; ++i) {
      const auto square = loss_.mean_square(i);
      const auto worst = loss_.worst(i);
      if (square && worst)
        all.add({.span = static_cast<double>(loss_.horizon(i)) * every_,
                 .typical = timebase::ps(square->sqrt_to_double()),
                 .worst = timebase::ps(worst->to_double()),
                 .tried = loss_.trials(i)});
    }
    return all;
  }

  // Forgets the record.
  void clear() noexcept {
    record_.clear();
    loss_.reset(record_);
    whole_ = {};
    skipped_ = 0;
  }

private:
  using past = history<2>;
  static constexpr std::size_t size = std::bit_ceil(Longest + Learn + 1);

  static constexpr std::array<std::uint64_t, most> in_readings(const config& given) noexcept {
    std::array<std::uint64_t, most> readings{};
    if (given.valid())
      for (std::size_t i = 0; i < most; ++i)
        readings[i] = static_cast<std::uint64_t>(
            given.after[i].seconds() / (*given.sample_every).seconds() + 0.5);
    return readings;
  }

  void take(std::int64_t ps, bool there) noexcept {
    const std::uint64_t now = record_.count();
    record_.push(ps); // 0 for one that is missing: no sum that has it in it is used
    there_[static_cast<std::size_t>(now % size)] = there;
    skipped_ += !there;
    for (std::size_t i = 0; i < most; ++i) {
      const std::uint64_t alone = loss_.horizon(i);
      if (now >= alone) // the last reading before the loss
        whole_[i] = there_[static_cast<std::size_t>((now - alone) % size)] ? whole_[i] + 1 : 0;
    }
    loss_.update(record_, [&](std::size_t i) { return there && whole_[i] >= Learn; });
  }

  timebase::fine_duration every_;
  std::array<past::entry, size> entries_{};
  past record_;
  std::array<bool, size> there_{};
  holdover<most> loss_;
  std::array<std::uint64_t, most> whole_{}; // readings without a hole up to each loss
  std::uint64_t skipped_ = 0;
};

} // namespace vtr::stability
