// A duration as people read it, to print (decision 0252 item 18):
//
//   0 ns   999 ns   2.500 ms   30.000 s   26 min 30 s   7 h 5 min   -1.500 us
//
// Below a minute it is what vtr::log writes: a unit and three decimals of it. From a minute
// on it is two whole units, and one when the second is 0. What is left over is cut, not
// rounded, so a text never says more than has passed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/time/time.hpp>

namespace vtr::time {

// Holds its characters itself, so it allocates nothing, and is good for as long as it lives:
//
//   std::printf("%s\n", time::text(took).c_str());
class text {
public:
  explicit constexpr text(duration length) noexcept {
    // The magnitude in unsigned bits: that of the shortest duration has no signed form.
    std::uint64_t ns = static_cast<std::uint64_t>(length.ns);
    if (length.ns < 0) {
      add("-");
      ns = 0 - ns;
    }
    if (ns >= an_hour)
      whole(ns / an_hour, " h", ns % an_hour / a_minute, " min");
    else if (ns >= a_minute)
      whole(ns / a_minute, " min", ns % a_minute / a_second, " s");
    else if (ns >= a_second)
      thousandths(ns / 1'000'000, " s");
    else if (ns >= 1'000'000)
      thousandths(ns / 1'000, " ms");
    else if (ns >= 1'000)
      thousandths(ns, " us");
    else
      whole(ns, " ns", 0, "");
  }

  // Ends with a 0, for printf.
  [[nodiscard]] constexpr const char* c_str() const noexcept { return chars_; }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {chars_, size_}; }

private:
  static constexpr std::uint64_t a_second = 1'000'000'000;
  static constexpr std::uint64_t a_minute = 60 * a_second;
  static constexpr std::uint64_t an_hour = 60 * a_minute;
  static constexpr std::string_view longest = "-2562047 h 47 min"; // duration::min()

  constexpr void add(std::string_view part) noexcept {
    for (const char c : part)
      chars_[size_++] = c;
  }
  constexpr void add(std::uint64_t number, std::size_t digits = 1) noexcept {
    size_ += charconv::format_integer(number, std::span(chars_).subspan(size_), digits);
  }
  constexpr void whole(std::uint64_t first, std::string_view unit, std::uint64_t second,
                       std::string_view smaller) noexcept {
    add(first);
    add(unit);
    if (second == 0)
      return;
    add(" ");
    add(second);
    add(smaller);
  }
  constexpr void thousandths(std::uint64_t count, std::string_view unit) noexcept {
    add(count / 1000);
    add(".");
    add(count % 1000, 3);
    add(unit);
  }

  char chars_[longest.size() + 1] = {}; // the text, then zeros
  std::size_t size_ = 0;                // of the text
};

} // namespace vtr::time
