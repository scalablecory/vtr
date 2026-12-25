// `exact_bits`: a long text as the nearest number, from all of its digits
// (detail/number_text.hpp).
//
// The decimal (decimal.hpp) is scaled by powers of two into [1/2, 1); then the bits of the
// format's significand are taken (53 for a double), rounded to nearest, ties to even. First
// with the decimal kept to `first_attempt_digits`: each dropped digit only lowers the
// value, by under 10^-57 of it over a whole conversion, so the result is the exact one
// unless the bits after the significand are just under a half (`near_half`). Only then,
// again with every digit (up to `decimal::capacity`), which is exact. A text whose first
// attempt is undecided agrees with a midpoint between two doubles to about 54 significant
// digits.
#include <iterator>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/detail/number_text.hpp>

namespace vtr::charconv::detail {
namespace {

// How far to shift so the decimal point moves by at most `digits` places (2^n < 10^n):
// the table up to 8 digits, then 3 bits a digit (8^n < 10^n), at most `max_shift` bits
// at once. Each shift is a pass over every digit, so the largest safe shift sets the
// decimal's cost near the ends of the range (README, "Known hazards").
constexpr int powers_of_two[] = {1, 3, 6, 9, 13, 16, 19, 23, 26};
int scaling_shift(int digits) noexcept {
  if (digits < static_cast<int>(std::size(powers_of_two)))
    return powers_of_two[digits];
  return digits < decimal::max_shift / 3 ? 3 * digits : decimal::max_shift;
}

// The significant digits of a parsed text into `dec`, up to its limit. `exponent` is that
// of `parsed`, for a text that has more than `kept_digits`.
void read_digits(std::string_view text, int exponent, decimal& dec) noexcept {
  dec.nd = 0;
  dec.dp = exponent + kept_digits;
  dec.truncated = false;
  for (const char c : text) {
    if (c == 'e' || c == 'E')
      break;
    const bool is_digit = c >= '0' && c <= '9';
    if (!is_digit || (c == '0' && dec.nd == 0)) // the sign, the point, a leading zero
      continue;
    if (dec.nd < dec.limit)
      dec.digits[dec.nd++] = static_cast<std::uint8_t>(c - '0');
    else if (c != '0')
      dec.truncated = true;
  }
}

// The decimal kept on the first attempt, and how close to a half (10^-half_window) its
// bits past the significand may be and still decide the rounding. Each shift drops under
// 10^-(first_attempt_digits - 1) of the value, there are under 50 of them from any input
// in range (about 1100 bits at up to max_shift a pass, plus the final and subnormal
// shifts), and the scaled value is under 2^54 < 10^17: the total error is under 10^-40,
// which half_window covers with room.
constexpr int first_attempt_digits = 60;
constexpr int half_window = 38;

// Whether the scaled decimal (its integer part the significand) is under a half by
// 10^-half_window or less, with digits dropped: then the exact value, a little higher,
// may be over the half. At a half exactly with digits dropped the exact value is over
// it, which `should_round_up` already takes as rounding up.
bool near_half(const decimal& dec) noexcept {
  if (!dec.truncated)
    return false; // nothing dropped: the digits are exact
  // The digit `at` places from the start: trailing zeros past nd, and leading ones before the
  // first, for a value under 1/10, which `read` does not ask about (to_bits' comment).
  const auto digit = [&dec](int at) { return at >= 0 && at < dec.nd ? dec.digits[at] : 0; };
  const int first = dec.dp; // the first digit past the integer part
  if (digit(first) != 4)
    return false;
  for (int at = first + 1; at < first + half_window; ++at)
    if (digit(at) != 9)
      return false;
  return true;
}

// The decimal to the format's bits, or an infinity's; false when digits were dropped
// (`limit` under `capacity`) and the rounding is too close to call. The decimal is not
// zero, and its value is, nearly, between half the format's least number and the end of its
// range: `read` asks only about a number that is near the middle of two that `nearest_bits`
// gave.
bool to_bits(decimal& dec, binary_format format, std::uint64_t& out_bits) noexcept {
  int exponent = 0;
  // Scale into [1/2, 1).
  while (dec.dp > 0) {
    const int n = scaling_shift(dec.dp);
    dec.shift(-n);
    exponent += n;
  }
  while (dec.dp < 0 || (dec.dp == 0 && dec.digits[0] < 5)) {
    const int n = scaling_shift(-dec.dp);
    dec.shift(n);
    exponent -= n;
  }
  --exponent;                             // [1/2, 1) is [1, 2) one binary place up
  if (exponent < format.least_exponent) { // subnormal: fewer significant bits
    const int n = format.least_exponent - exponent;
    dec.shift(-n);
    exponent += n;
  }
  dec.shift(1 + format.fraction_bits);
  if (dec.limit < decimal::capacity && near_half(dec))
    return false;
  // The significand's first bit is not stored: it adds one to an exponent one too low. A
  // subnormal has no such bit, and rounding up to one bit more carries into the exponent,
  // up to the infinity's.
  out_bits =
      (static_cast<std::uint64_t>(exponent - format.least_exponent) << format.fraction_bits) +
      dec.rounded_integer();
  return true;
}

} // namespace

std::uint64_t exact_bits(std::string_view text, int exponent, binary_format format) noexcept {
  decimal dec;
  std::uint64_t bits = 0;
  dec.limit = first_attempt_digits;
  read_digits(text, exponent, dec);
  if (!to_bits(dec, format, bits)) { // again, with every digit
    dec.limit = decimal::capacity;
    read_digits(text, exponent, dec);
    (void)to_bits(dec, format, bits);
  }
  return bits;
}

} // namespace vtr::charconv::detail
