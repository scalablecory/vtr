// Four types for what gets mixed up when a program deals with clocks (decision 0249):
//
//   fine_duration  a time, below a nanosecond too: ns(2.1), us(5), ms(40), s(60)
//   offset         how far a clock is from right: ahead(ms(40)), behind(ms(40))
//   parts          a fraction: per_million(5), per_billion(20)
//   rate           how fast a clock runs: fast(per_million(5)), slow(per_million(5))
//
// Each is one double and is read with its unit in a word: `off.behind().ms()`,
// `runs.fast().per_million()`. None converts to a double, and an offset or a rate to no
// other type, so the direction of an error is always said: the sign of a bare number is
// what makes a loop run away. What is read against its direction is negative: `behind()`
// of a clock that is ahead by 40 ms is -40 ms.
//
// A double holds 15 digits: a day to 15 picoseconds, a year to 5 nanoseconds. A moment
// needs more and is a timebase::instant. Nothing here checks for a NaN: a type that takes
// readings does, with finite().
#pragma once

#include <compare>
#include <concepts>

#include <vtr/time/time.hpp>

namespace vtr::timebase {

// A value that a configuration has to be given, because no default would be right: a
// struct with such a member does not compile when it is left out. It takes what a T takes.
template <class T>
class required {
public:
  template <class U>
    requires std::convertible_to<const U&, T>
  // NOLINTNEXTLINE(google-explicit-constructor): it stands for the value itself
  constexpr required(const U& value) noexcept : value_(value) {}
  // NOLINTNEXTLINE(google-explicit-constructor)
  constexpr operator T() const noexcept { return value_; }
  [[nodiscard]] constexpr const T& operator*() const noexcept { return value_; }

private:
  T value_;
};

// A length of time, in seconds inside. A time::duration converts to it (rounded to a
// double's 15 digits), so an API that takes one takes both.
class fine_duration {
public:
  constexpr fine_duration() noexcept = default;
  // NOLINTNEXTLINE(google-explicit-constructor): the same quantity, for programs that have it
  constexpr fine_duration(time::duration whole) noexcept
      : seconds_(static_cast<double>(whole.ns) / 1e9) {}
  static constexpr fine_duration from_seconds(double seconds) noexcept {
    fine_duration d;
    d.seconds_ = seconds;
    return d;
  }

  [[nodiscard]] constexpr double seconds() const noexcept { return seconds_; }
  [[nodiscard]] constexpr double ms() const noexcept { return seconds_ * 1e3; }
  [[nodiscard]] constexpr double us() const noexcept { return seconds_ * 1e6; }
  [[nodiscard]] constexpr double ns() const noexcept { return seconds_ * 1e9; }
  [[nodiscard]] constexpr double ps() const noexcept { return seconds_ * 1e12; }
  // Neither a NaN nor an infinity.
  [[nodiscard]] constexpr bool finite() const noexcept { return seconds_ - seconds_ == 0.0; }

  friend constexpr fine_duration operator+(fine_duration a, fine_duration b) noexcept {
    return from_seconds(a.seconds_ + b.seconds_);
  }
  friend constexpr fine_duration operator-(fine_duration a, fine_duration b) noexcept {
    return from_seconds(a.seconds_ - b.seconds_);
  }
  constexpr fine_duration operator-() const noexcept { return from_seconds(-seconds_); }
  friend constexpr fine_duration operator*(fine_duration d, double times) noexcept {
    return from_seconds(d.seconds_ * times);
  }
  friend constexpr fine_duration operator*(double times, fine_duration d) noexcept {
    return from_seconds(times * d.seconds_);
  }
  friend constexpr fine_duration operator/(fine_duration d, double by) noexcept {
    return from_seconds(d.seconds_ / by);
  }
  // How many times `b` goes into `a`.
  friend constexpr double operator/(fine_duration a, fine_duration b) noexcept {
    return a.seconds_ / b.seconds_;
  }
  friend constexpr auto operator<=>(fine_duration, fine_duration) noexcept = default;

private:
  double seconds_ = 0.0;
};

constexpr fine_duration s(double count) noexcept { return fine_duration::from_seconds(count); }
constexpr fine_duration ms(double count) noexcept { return s(count / 1e3); }
constexpr fine_duration us(double count) noexcept { return s(count / 1e6); }
constexpr fine_duration ns(double count) noexcept { return s(count / 1e9); }
constexpr fine_duration ps(double count) noexcept { return s(count / 1e12); }

// How far a clock is from right. Offsets add: a clock ahead by 3 ms that is set forward by
// 1 is `ahead(ms(3)) + ahead(ms(1))`.
class offset {
public:
  constexpr offset() noexcept = default; // right

  [[nodiscard]] constexpr fine_duration ahead() const noexcept { return ahead_; }
  [[nodiscard]] constexpr fine_duration behind() const noexcept { return -ahead_; }
  // Without the direction; never negative.
  [[nodiscard]] constexpr fine_duration size() const noexcept {
    return ahead_.seconds() < 0 ? -ahead_ : ahead_;
  }
  [[nodiscard]] constexpr bool finite() const noexcept { return ahead_.finite(); }

  friend constexpr offset operator+(offset a, offset b) noexcept {
    return offset(a.ahead_ + b.ahead_);
  }
  friend constexpr offset operator-(offset a, offset b) noexcept {
    return offset(a.ahead_ - b.ahead_);
  }
  friend constexpr bool operator==(offset, offset) noexcept = default;
  friend constexpr offset ahead(fine_duration by) noexcept;
  friend constexpr offset behind(fine_duration by) noexcept;

private:
  constexpr explicit offset(fine_duration ahead) noexcept : ahead_(ahead) {}
  fine_duration ahead_{};
};

constexpr offset ahead(fine_duration by) noexcept { return offset(by); }
constexpr offset behind(fine_duration by) noexcept { return offset(-by); }

// A fraction, as data sheets give one: 5 ppm, 20 ppb.
class parts {
public:
  constexpr parts() noexcept = default;
  static constexpr parts from_fraction(double fraction) noexcept {
    parts p;
    p.fraction_ = fraction;
    return p;
  }

  [[nodiscard]] constexpr double fraction() const noexcept { return fraction_; }
  [[nodiscard]] constexpr double per_million() const noexcept { return fraction_ * 1e6; }
  [[nodiscard]] constexpr double per_billion() const noexcept { return fraction_ * 1e9; }
  // This fraction of a time: 5 ppm of a day are 0.43 s.
  [[nodiscard]] constexpr fine_duration of(fine_duration time) const noexcept {
    return time * fraction_;
  }
  [[nodiscard]] constexpr bool finite() const noexcept { return fraction_ - fraction_ == 0.0; }

  constexpr parts operator-() const noexcept { return from_fraction(-fraction_); }
  friend constexpr auto operator<=>(parts, parts) noexcept = default;

private:
  double fraction_ = 0.0;
};

constexpr parts per_million(double count) noexcept { return parts::from_fraction(count / 1e6); }
constexpr parts per_billion(double count) noexcept { return parts::from_fraction(count / 1e9); }

// How fast a clock runs against a right one.
class rate {
public:
  constexpr rate() noexcept = default; // right

  [[nodiscard]] constexpr parts fast() const noexcept { return fast_; }
  [[nodiscard]] constexpr parts slow() const noexcept { return -fast_; }
  // Without the direction; never negative.
  [[nodiscard]] constexpr parts size() const noexcept {
    return fast_.fraction() < 0 ? -fast_ : fast_;
  }
  // How much further ahead a clock of this rate is after `time`.
  [[nodiscard]] constexpr offset gained_in(fine_duration time) const noexcept {
    return ahead(fast_.of(time));
  }
  [[nodiscard]] constexpr bool finite() const noexcept { return fast_.finite(); }

  friend constexpr rate operator+(rate a, rate b) noexcept {
    return rate(parts::from_fraction(a.fast_.fraction() + b.fast_.fraction()));
  }
  friend constexpr rate operator-(rate a, rate b) noexcept {
    return rate(parts::from_fraction(a.fast_.fraction() - b.fast_.fraction()));
  }
  friend constexpr bool operator==(rate, rate) noexcept = default;
  friend constexpr rate fast(parts by) noexcept;
  friend constexpr rate slow(parts by) noexcept;

private:
  constexpr explicit rate(parts fast) noexcept : fast_(fast) {}
  parts fast_{};
};

constexpr rate fast(parts by) noexcept { return rate(by); }
constexpr rate slow(parts by) noexcept { return rate(-by); }

} // namespace vtr::timebase
