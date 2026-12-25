// `to_double`: a number's text as the nearest double (floating.hpp).
//
// The first 19 significant digits and an exponent are read into integers. A number that
// people write ("12.25") then takes one division (`short_value`); for any other
// `nearest_bits` rounds them (detail/powers.hpp). That is the whole answer when the text
// has no more digits. When digits other than zero were left out, the number lies between
// the 19 digits and the same digits plus one in the last place: if both round to the same
// double, so does the number. Else, for about one long text in a thousand, it goes through
// the decimal (decimal.hpp).
//
// The decimal: scale it by powers of two into [1/2, 1), then take 53 bits rounded to
// nearest, ties to even. First with the decimal kept to `first_attempt_digits`: each
// dropped digit only lowers the value, by under 10^-57 of it over a whole conversion, so
// the result is the exact one unless the bits past the 53rd are just under a half
// (`near_half`). Only then, again with every digit (up to `decimal::capacity`), which is
// exact. A text whose first attempt is undecided agrees with a midpoint between two
// doubles to about 54 significant digits.
#include <bit>
#include <iterator>
#include <optional>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/detail/powers.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {
namespace {

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// The most significant digits that always fit in 64 bits.
constexpr int kept_digits = 19;

// The counts of digits saturate here, and the exponent stops growing once it reaches it
// (ending under ten times it), so no int overflows ("1e99999999999"). Below it every count
// is exact: a text whose counts reach it is over 100 MB, and the README states the limit.
constexpr int exponent_clamp = 100'000'000;

// What a text says. The value is `significand` * 10^`exponent`, or a little more when
// `more_digits`; then the significand has all of `kept_digits`.
struct parsed {
  std::uint64_t significand = 0;
  int exponent = 0;
  bool negative = false;
  bool more_digits = false; // digits other than zero were left out
};

// Reads the whole of `text`; whether it is floating.hpp's grammar:
// `-?(D+(\.D*)?|\.D+)([eE][+-]?D+)?`.
bool parse(std::string_view text, parsed& out) noexcept {
  const std::size_t size = text.size();
  std::size_t at = 0;
  int kept = 0;                            // significant digits in the significand
  int point = 0;                           // the exponent that the point's place gives
  const auto digits = [&](bool fraction) { // whether there is one at least
    const std::size_t start = at;
    for (; at < size && is_digit(text[at]); ++at) {
      const int digit = text[at] - '0';
      if (kept < kept_digits) {
        out.significand = out.significand * 10 + static_cast<unsigned>(digit);
        kept += out.significand != 0 ? 1 : 0; // a leading zero is not significant
        point -= fraction && point > -exponent_clamp ? 1 : 0;
      } else {
        out.more_digits |= digit != 0;
        point += !fraction && point < exponent_clamp ? 1 : 0;
      }
    }
    return at != start;
  };
  if (at < size && text[at] == '-') {
    out.negative = true;
    ++at;
  }
  bool any = digits(false);
  if (at < size && text[at] == '.') {
    ++at;
    any |= digits(true);
  }
  if (!any)
    return false;
  int exponent = 0;
  if (at < size && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    const bool down = at < size && text[at] == '-';
    if (at < size && (text[at] == '+' || text[at] == '-'))
      ++at;
    const std::size_t start = at;
    for (; at < size && is_digit(text[at]); ++at)
      if (exponent < exponent_clamp)
        exponent = exponent * 10 + (text[at] - '0');
    if (at == start)
      return false;
    if (down)
      exponent = -exponent;
  }
  out.exponent = point + exponent;
  return at == size;
}

// IEEE 754 binary64.
constexpr int mantissa_bits = 52;
constexpr int bias = -1023;
constexpr int max_biased = 2047;
constexpr std::uint64_t infinity = std::uint64_t{max_biased} << mantissa_bits;

// How far to shift so the decimal point moves by at most `digits` places (2^n < 10^n):
// the table up to 8 digits, then 3 bits a digit (8^n < 10^n), at most `max_shift` bits
// at once. Each shift is a pass over every digit, so the largest safe shift sets the
// decimal's cost near the ends of the range (README, "Known hazards").
constexpr int powers_of_two[] = {1, 3, 6, 9, 13, 16, 19, 23, 26};
int scaling_shift(int digits) noexcept {
  if (digits < static_cast<int>(std::size(powers_of_two)))
    return powers_of_two[digits];
  return digits < detail::decimal::max_shift / 3 ? 3 * digits : detail::decimal::max_shift;
}

// The significant digits of a parsed text into `dec`, up to its limit. `exponent` is that
// of `parsed`, for a text that has more than `kept_digits`.
void read_digits(std::string_view text, int exponent, detail::decimal& dec) noexcept {
  dec.nd = 0;
  dec.dp = exponent + kept_digits;
  dec.truncated = false;
  for (const char c : text) {
    if (c == 'e' || c == 'E')
      break;
    if (!is_digit(c) || (c == '0' && dec.nd == 0)) // the sign, the point, a leading zero
      continue;
    if (dec.nd < dec.limit)
      dec.digits[dec.nd++] = static_cast<std::uint8_t>(c - '0');
    else if (c != '0')
      dec.truncated = true;
  }
}

// The decimal kept on the first attempt, and how close to a half (10^-half_window) its
// bits past the 53rd may be and still decide the rounding. Each shift drops under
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
bool near_half(const detail::decimal& dec) noexcept {
  if (!dec.truncated)
    return false; // nothing dropped: the digits are exact
  // The digit `at` places from the start: leading zeros before it when dp < 0 (a value
  // under 1, the significand of a subnormal rounding to 0 or 1), trailing ones past nd.
  const auto digit = [&dec](int at) { return at >= 0 && at < dec.nd ? dec.digits[at] : 0; };
  const int first = dec.dp; // the first digit past the integer part
  if (digit(first) != 4)
    return false;
  for (int at = first + 1; at < first + half_window; ++at)
    if (digit(at) != 9)
      return false;
  return true;
}

// The decimal to binary64 bits, or an infinity's; false when digits were dropped (`limit`
// under `capacity`) and the rounding is too close to call. The decimal is not zero, and
// its value is between half the least subnormal and 2^1024, nearly: `to_double` asks only
// about a number that is near the middle of two that `nearest_bits` gave.
bool to_bits(detail::decimal& dec, std::uint64_t& out_bits) noexcept {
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
  --exponent;                // [1/2, 1) is [1, 2) one binary place up
  if (exponent < bias + 1) { // subnormal: fewer significant bits
    const int n = bias + 1 - exponent;
    dec.shift(-n);
    exponent += n;
  }
  dec.shift(1 + mantissa_bits);
  if (dec.limit < detail::decimal::capacity && near_half(dec))
    return false;
  // The significand's first bit is not stored: it adds one to an exponent one too low. A
  // subnormal has no such bit, and rounding up to 2^53 carries into the exponent, up to
  // the infinity's.
  out_bits =
      (static_cast<std::uint64_t>(exponent - bias - 1) << mantissa_bits) + dec.rounded_integer();
  return true;
}

// The bits of a text whose first digits did not decide them, without its sign. Out of
// line: only it needs the decimal's 820 bytes of stack.
[[gnu::noinline]] std::uint64_t exact_bits(std::string_view text, int exponent) noexcept {
  detail::decimal dec;
  std::uint64_t bits = 0;
  dec.limit = first_attempt_digits;
  read_digits(text, exponent, dec);
  if (!to_bits(dec, bits)) { // again, with every digit
    dec.limit = detail::decimal::capacity;
    read_digits(text, exponent, dec);
    (void)to_bits(dec, bits);
  }
  return bits;
}

// The value of a number with few digits (Clinger 1990), or no value: a significand and a
// power of five that a double both holds exactly are multiplied or divided once, which
// rounds correctly, and then scaled by a power of two, which is exact.
std::optional<double> short_value(const parsed& number) noexcept {
  constexpr std::uint64_t max_exact = std::uint64_t{1} << (mantissa_bits + 1);
  constexpr int greatest = 22; // 5^22 is under 2^53
  if (number.more_digits || number.significand > max_exact || number.exponent < -greatest ||
      number.exponent > greatest)
    return std::nullopt;
  const int power = number.exponent < 0 ? -number.exponent : number.exponent;
  const auto five = static_cast<double>(detail::powers_of_five[static_cast<unsigned>(power)]);
  const auto scale = std::bit_cast<double>(static_cast<std::uint64_t>(number.exponent - bias)
                                           << mantissa_bits); // 2^exponent
  const auto value = static_cast<double>(number.significand);
  const double result = (number.exponent < 0 ? value / five : value * five) * scale;
  return number.negative ? -result : result;
}

} // namespace

std::expected<double, error> to_double(std::string_view text) noexcept {
  parsed number;
  if (!parse(text, number))
    return std::unexpected(error::invalid);
  if (const std::optional<double> value = short_value(number))
    return *value;
  std::uint64_t bits = detail::nearest_bits(number.significand, number.exponent, detail::binary64);
  if (number.more_digits &&
      bits != detail::nearest_bits(number.significand + 1, number.exponent, detail::binary64))
    bits = exact_bits(text, number.exponent);
  if (bits == infinity)
    return std::unexpected(error::out_of_range);
  return std::bit_cast<double>(bits | std::uint64_t{number.negative} << 63);
}

} // namespace vtr::charconv
