// `format_double`: the shortest text that reads back to a double (floating.hpp).
//
// The digits: a whole number under 2^53 is its own shortest form (any other candidate
// with fewer significant digits differs by at least 1, more than half the spacing of
// doubles there). For every other double `shortest_digits` finds them (detail/powers.hpp).
// The layout: `std::to_chars`'s, fixed or scientific, whichever is shorter, fixed on a tie.
#include <bit>
#include <cstdint>
#include <vtr/charconv/detail/powers.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv {
namespace {

constexpr int mantissa_bits = 52;
constexpr int bias = -1023;
constexpr int min_exponent = bias + 1; // of a normal double, and of every subnormal

// The digits of a number, as characters: 0.text[0]text[1]... * 10^dp. A whole number
// written in full has the most: 22 (`scientific`).
struct digit_text {
  char text[22];
  int nd = 0;
  int dp = 0;

  // Puts the digits of `value` after those that are there, at least `least` of them.
  void add(std::uint64_t value, int least) noexcept {
    int count = 1;
    for (std::uint64_t rest = value; rest >= 10; rest /= 10)
      ++count;
    if (count < least)
      count = least;
    for (int i = nd + count; i-- > nd; value /= 10)
      text[i] = static_cast<char>('0' + value % 10);
    nd += count;
  }
};

// Whether std::to_chars lays out `nd` digits with decimal point `dp` in scientific form:
// when that is shorter than the fixed form.
bool scientific(int nd, int dp) noexcept {
  const int sci_exponent = dp - 1;
  const int abs_exponent = sci_exponent < 0 ? -sci_exponent : sci_exponent;
  const int exponent_digits = abs_exponent >= 100 ? 3 : 2;
  const int sci_length = nd + (nd > 1 ? 1 : 0) + 2 + exponent_digits;
  int fixed_length = 0;
  if (dp <= 0)
    fixed_length = 2 - dp + nd; // 0.000ddd
  else if (dp >= nd)
    fixed_length = dp; // ddd000
  else
    fixed_length = nd + 1; // dd.ddd
  return sci_length < fixed_length;
}

// Writes the digits as std::to_chars lays them out.
std::size_t lay_out(bool negative, const digit_text& digits, char* out) noexcept {
  const int nd = digits.nd;
  const int dp = digits.dp;
  char* cursor = out;
  const auto digit = [&](int i) { *cursor++ = digits.text[i]; };
  if (negative)
    *cursor++ = '-';
  const int sci_exponent = dp - 1;
  const int abs_exponent = sci_exponent < 0 ? -sci_exponent : sci_exponent;
  if (scientific(nd, dp)) {
    digit(0);
    if (nd > 1) {
      *cursor++ = '.';
      for (int i = 1; i < nd; ++i)
        digit(i);
    }
    *cursor++ = 'e';
    *cursor++ = sci_exponent < 0 ? '-' : '+';
    if (abs_exponent >= 100)
      *cursor++ = static_cast<char>('0' + abs_exponent / 100);
    *cursor++ = static_cast<char>('0' + abs_exponent / 10 % 10);
    *cursor++ = static_cast<char>('0' + abs_exponent % 10);
  } else if (dp <= 0) {
    *cursor++ = '0';
    *cursor++ = '.';
    for (int i = dp; i < 0; ++i)
      *cursor++ = '0';
    for (int i = 0; i < nd; ++i)
      digit(i);
  } else {
    for (int i = 0; i < dp && i < nd; ++i)
      digit(i);
    for (int i = nd; i < dp; ++i)
      *cursor++ = '0';
    if (dp < nd) {
      *cursor++ = '.';
      for (int i = dp; i < nd; ++i)
        digit(i);
    }
  }
  return static_cast<std::size_t>(cursor - out);
}

} // namespace

std::size_t format_double(double value, std::span<char, max_double_chars> out) noexcept {
  const auto bits = std::bit_cast<std::uint64_t>(value);
  const bool negative = (bits >> 63) != 0;
  const auto biased = static_cast<int>((bits >> mantissa_bits) & 0x7ff);
  const std::uint64_t fraction = bits & ((std::uint64_t{1} << mantissa_bits) - 1);
  VTR_ASSERT(biased != 0x7ff); // NaN and infinities: the precondition
  if (biased == 0 && fraction == 0) {
    char* p = out.data();
    if (negative)
      *p++ = '-';
    *p++ = '0';
    return static_cast<std::size_t>(p - out.data());
  }
  // value = mant * 2^exp
  const std::uint64_t mant = biased == 0 ? fraction : fraction | std::uint64_t{1} << mantissa_bits;
  const int exp = (biased == 0 ? min_exponent : biased + bias) - mantissa_bits;
  digit_text digits;
  if (exp <= 0 && exp >= -mantissa_bits && (mant & ((std::uint64_t{1} << -exp) - 1)) == 0) {
    digits.add(mant >> -exp, 1); // whole, 1 to 2^53 - 1
    digits.dp = digits.nd;
    while (digits.text[digits.nd - 1] == '0') // trailing zeros are not digits
      --digits.nd;
  } else {
    // The next double down is half as far away at a power of two, but not at the least
    // normal one: the subnormals have its spacing.
    const auto shortest = detail::shortest_digits(mant, exp, fraction == 0 && biased > 1);
    digits.add(shortest.digits, 1);
    digits.dp = digits.nd + shortest.exponent;
    if (shortest.exponent > 0 && !scientific(digits.nd, digits.dp)) {
      // A whole number written in full: every text of that length reads back, and
      // std::to_chars picks the exact one (the nearest), so its digits are the value's
      // own. It is under 10^22, so exp is at most 21 and none of the shifts overflows.
      constexpr std::uint64_t billion = 1'000'000'000;
      const int first = exp < 11 ? exp : 11;
      const std::uint64_t scaled = mant << first;
      const std::uint64_t low = (scaled % billion) << (exp - first);
      digits.nd = 0;
      digits.add(((scaled / billion) << (exp - first)) + low / billion, 1);
      digits.add(low % billion, 9);
    }
  }
  return lay_out(negative, digits, out.data());
}

} // namespace vtr::charconv
