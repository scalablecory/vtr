// An exact decimal of up to 800 significant digits, for converting doubles to and from
// text with no tables (decision 0109). The algorithm is the "simple decimal conversion"
// of the Go standard library's strconv (decimal.go, and the slow paths of atof.go and
// ftoa.go), written here from its description: multiply or divide the decimal by powers
// of two, digit by digit, until the binary exponent and 53 significant bits fall out
// (reading), or expand a double's exact value and round it to the shortest digits inside
// its rounding interval (writing).
//
// Why 800 digits suffice: the exact value of any double, and the exact midpoint between
// two adjacent doubles, has at most 767 significant digits; digits past 800 can only
// tell whether the value is above a midpoint, which `truncated` records.
#pragma once

#include <cstdint>

namespace vtr::charconv::detail {

struct decimal {
  static constexpr int capacity = 800;
  // The most digits one left shift adds: ceil(max_shift * log10(2)), for max_shift = 60.
  static constexpr int shift_slack = 19;
  // The largest shift done at once: n * 10 + 9 stays under 2^64 for n < 2^60.
  static constexpr int max_shift = 60;

  // Digit values 0 to 9 (not characters), most significant first; `nd` of them in use.
  // The value is 0.digits[0]digits[1]... times 10^dp. Not initialized (820 bytes cleared
  // per conversion cost the short path half its time): only the first nd are ever read.
  std::uint8_t digits[capacity + shift_slack + 1];
  int nd = 0;
  int dp = 0;
  // The most digits kept, at most `capacity`: fewer make every shift cheaper and the
  // value a lower bound of the exact one (to_double.cpp's first attempt).
  int limit = capacity;
  bool negative = false;
  // Non-zero digits were dropped past `limit`: the value is a little over the digits.
  bool truncated = false;

  // Sets the value to the integer `v` (positive).
  void assign(std::uint64_t v) noexcept;
  // Multiplies by 2^k (k > 0) or divides by 2^-k (k < 0), exactly up to `limit` digits.
  void shift(int k) noexcept;
  // The integer part, rounded to nearest (ties to even); all ones past 20 digits.
  [[nodiscard]] std::uint64_t rounded_integer() const noexcept;
  // Whether rounding to `n` digits goes up (ties to even, `truncated` breaking a tie up).
  [[nodiscard]] bool should_round_up(int n) const noexcept;
  // Rounds to `n` digits: to nearest, down (truncates) or up.
  void round(int n) noexcept;
  void round_down(int n) noexcept;
  void round_up(int n) noexcept;

private:
  void left_shift(int k) noexcept;
  void right_shift(int k) noexcept;
  void trim() noexcept;
};

} // namespace vtr::charconv::detail
