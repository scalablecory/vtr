// `shortest_text`: the shortest text that reads back to a double or a float
// (detail/number_text.hpp).
//
// The digits: a whole number that the significand holds is its own shortest form (any other
// candidate with fewer significant digits differs by at least 1, more than half the spacing
// of the format there). For every other number `shortest_digits` finds them
// (detail/powers.hpp). The layout: `std::to_chars`'s, fixed or scientific, whichever is
// shorter, fixed on a tie.
#include <vtr/charconv/detail/number_text.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv::detail {
namespace {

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

std::size_t shortest_text(std::uint64_t bits, bool negative, binary_format format,
                          char* out) noexcept {
  const std::uint64_t first_bit = std::uint64_t{1} << format.fraction_bits;
  const auto biased = static_cast<int>(bits >> format.fraction_bits);
  const std::uint64_t fraction = bits & (first_bit - 1);
  VTR_ASSERT(biased != format.infinity_exponent); // NaN and infinities: the precondition
  if (bits == 0) {
    char* p = out;
    if (negative)
      *p++ = '-';
    *p++ = '0';
    return static_cast<std::size_t>(p - out);
  }
  // value = mant * 2^exp; a subnormal has the exponent of the least normal number.
  const std::uint64_t mant = biased == 0 ? fraction : fraction | first_bit;
  const int exp = (biased == 0 ? 0 : biased - 1) + format.least_exponent - format.fraction_bits;
  digit_text digits;
  if (exp <= 0 && exp >= -format.fraction_bits && (mant & ((std::uint64_t{1} << -exp) - 1)) == 0) {
    digits.add(mant >> -exp, 1); // whole, from 1
    digits.dp = digits.nd;
    while (digits.text[digits.nd - 1] == '0') // trailing zeros are not digits
      --digits.nd;
  } else {
    // The next number down is half as far away at a power of two, but not at the least
    // normal one: the subnormals have its spacing.
    const auto shortest = shortest_digits(mant, exp, fraction == 0 && biased > 1);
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
      const std::uint64_t high = ((scaled / billion) << (exp - first)) + low / billion;
      if (high != 0)
        digits.add(high, 1);
      digits.add(low % billion, high != 0 ? 9 : 1); // a float's may have only 8 digits
    }
  }
  return lay_out(negative, digits, out);
}

} // namespace vtr::charconv::detail
