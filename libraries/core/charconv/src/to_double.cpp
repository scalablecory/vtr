// `to_double`: a number's text as the nearest double (floating.hpp).
//
// Short path (Clinger 1990): at most 19 significant digits whose integer is at most 2^53,
// and a decimal exponent within the exactly representable powers of ten (10^0 to 10^22):
// one IEEE multiplication or division of two exact doubles, which rounds correctly.
// Every other number goes through the decimal (decimal.hpp): scale it by powers of two
// into [1/2, 1), then take 53 bits rounded to nearest, ties to even. First with the
// decimal kept to `first_attempt_digits`: each dropped digit only lowers the value, by
// under 10^-57 of it over a whole conversion, so the result is the exact one unless the
// bits past the 53rd are just under a half (`near_half`). Only then, again with every
// digit (up to `decimal::capacity`), which is exact. A text whose first attempt is
// undecided agrees with a midpoint between two doubles to about 54 significant digits.
#include <bit>
#include <cstring>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/floating.hpp>

namespace vtr::charconv {
namespace {

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Whether `text` is the whole of floating.hpp's grammar:
// `-?(D+(\.D*)?|\.D+)([eE][+-]?D+)?`.
bool valid_text(std::string_view text) noexcept {
  std::size_t at = 0;
  const std::size_t size = text.size();
  const auto digits = [&] { // how many, from `at`
    const std::size_t start = at;
    while (at < size && is_digit(text[at]))
      ++at;
    return at - start;
  };
  if (at < size && text[at] == '-')
    ++at;
  std::size_t mantissa_digits = digits();
  if (at < size && text[at] == '.') {
    ++at;
    mantissa_digits += digits();
  }
  if (mantissa_digits == 0)
    return false;
  if (at < size && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    if (at < size && (text[at] == '+' || text[at] == '-'))
      ++at;
    if (digits() == 0)
      return false;
  }
  return at == size;
}

// IEEE 754 binary64.
constexpr int mantissa_bits = 52;
constexpr int exponent_bits = 11;
constexpr int bias = -1023;

// 10^0 to 10^22, each exact in binary64.
constexpr double exact_powers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                   1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                   1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// How far to shift so the decimal point moves by at most `digits` places (2^n < 10^n):
// the table up to 8 digits, then 3 bits a digit (8^n < 10^n), at most `max_shift` bits
// at once. Each shift is a pass over every digit, so the largest safe shift sets the
// exact path's cost near the ends of the range (README, "Known hazards").
constexpr int powers_of_two[] = {1, 3, 6, 9, 13, 16, 19, 23, 26};
int scaling_shift(int digits) noexcept {
  if (digits < static_cast<int>(std::size(powers_of_two)))
    return powers_of_two[digits];
  return digits < detail::decimal::max_shift / 3 ? 3 * digits : detail::decimal::max_shift;
}
// The counts of leading zeros and of digits saturate here, and the exponent stops growing
// once it reaches it (ending under ten times it), so no int overflows ("1e99999999999").
// Below it every count is exact: a text whose counts reach it is over 100 MB, and the
// README states the limit.
constexpr int exponent_clamp = 100'000'000;

double from_bits(std::uint64_t bits) noexcept { return std::bit_cast<double>(bits); }

// The short path's view of a number: value = significand * 10^exponent when it has at
// most 19 significant digits.
struct parsed {
  std::uint64_t significand = 0; // the first 19 significant digits
  int significant_digits = 0;    // all of them, leading zeros excluded
  int exponent = 0;              // of the significand, as an integer of all the digits
};

// The exponent part of a validated number ("e-12", or empty for none), no longer growing
// once it reaches exponent_clamp.
int read_exponent(std::string_view part) noexcept {
  if (part.empty())
    return 0;
  std::size_t at = 1; // past 'e' or 'E'
  const bool negative = part[at] == '-';
  if (part[at] == '+' || part[at] == '-')
    ++at;
  int exponent = 0;
  for (; at < part.size(); ++at)
    if (exponent < exponent_clamp)
      exponent = exponent * 10 + (part[at] - '0');
  return negative ? -exponent : exponent;
}

// The digits of `text` (already validated) into `dec`, and the short path's view of them.
parsed read_digits(std::string_view text, detail::decimal& dec) noexcept {
  parsed view;
  std::size_t at = 0;
  if (text[at] == '-') {
    dec.negative = true;
    ++at;
  }
  bool saw_point = false;
  int fraction_digits = 0; // significant or trailing digits after the point
  for (; at < text.size(); ++at) {
    const char c = text[at];
    if (c == '.') {
      saw_point = true;
      dec.dp = view.significant_digits;
      continue;
    }
    if (!is_digit(c))
      break;
    if (saw_point && fraction_digits < exponent_clamp)
      ++fraction_digits;
    if (c == '0' && view.significant_digits == 0) { // a leading zero
      if (dec.dp > -exponent_clamp)
        --dec.dp;
      continue;
    }
    if (view.significant_digits < 19)
      view.significand = view.significand * 10 + static_cast<std::uint64_t>(c - '0');
    if (view.significant_digits < exponent_clamp)
      ++view.significant_digits;
    if (dec.nd < dec.limit)
      dec.digits[dec.nd++] = static_cast<std::uint8_t>(c - '0');
    else if (c != '0')
      dec.truncated = true;
  }
  if (!saw_point)
    dec.dp = view.significant_digits;
  const int exponent = read_exponent(text.substr(at));
  dec.dp += exponent;
  // value = digits-as-integer * 10^(exponent - fraction digits); trailing zeros of the
  // fraction are part of the integer, which is fine (the short path checks the size).
  view.exponent = exponent - fraction_digits;
  return view;
}

// Whether `p` takes the short path, and its value if so.
bool short_path(const parsed& p, bool negative, double& out_value) noexcept {
  constexpr std::uint64_t max_exact = std::uint64_t{1} << 53;
  if (p.significant_digits > 19 || p.significand > max_exact)
    return false;
  if (p.exponent < -22 || p.exponent > 22)
    return false;
  auto value = static_cast<double>(p.significand);
  value = p.exponent >= 0 ? value * exact_powers[p.exponent] : value / exact_powers[-p.exponent];
  out_value = negative ? -value : value;
  return true;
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

// What to_bits found.
enum class bits_outcome : std::uint8_t { found, overflow, undecided };

// The decimal to binary64 bits. `undecided` only when digits were dropped (`limit` under
// `capacity`) and the rounding is too close to call.
bits_outcome to_bits(detail::decimal& dec, std::uint64_t& out_bits) noexcept {
  int exponent = 0;
  std::uint64_t mantissa = 0;
  const std::uint64_t sign = dec.negative ? std::uint64_t{1} << 63 : 0;
  if (dec.nd == 0 || dec.dp < -330) { // zero, or under half the smallest subnormal
    out_bits = sign;
    return bits_outcome::found;
  }
  if (dec.dp > 310)
    return bits_outcome::overflow;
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
  constexpr int max_biased = (1 << exponent_bits) - 1;
  if (exponent - bias >= max_biased)
    return bits_outcome::overflow; // the exact value is no lower
  dec.shift(1 + mantissa_bits);
  if (dec.limit < detail::decimal::capacity && near_half(dec))
    return bits_outcome::undecided;
  mantissa = dec.rounded_integer();
  if (mantissa == std::uint64_t{2} << mantissa_bits) { // rounding carried out a bit
    mantissa >>= 1;
    ++exponent;
    if (exponent - bias >= max_biased)
      return bits_outcome::overflow;
  }
  if ((mantissa & (std::uint64_t{1} << mantissa_bits)) == 0)
    exponent = bias; // subnormal or zero
  out_bits = sign | (mantissa & ((std::uint64_t{1} << mantissa_bits) - 1)) |
             (static_cast<std::uint64_t>(exponent - bias) << mantissa_bits);
  return bits_outcome::found;
}

} // namespace

std::expected<double, error> to_double(std::string_view text) noexcept {
  if (!valid_text(text))
    return std::unexpected(error::invalid);
  detail::decimal dec;
  dec.limit = first_attempt_digits;
  const parsed p = read_digits(text, dec);
  double value = 0;
  if (short_path(p, dec.negative, value))
    return value;
  std::uint64_t bits = 0;
  bits_outcome outcome = to_bits(dec, bits);
  if (outcome == bits_outcome::undecided) { // again, with every digit
    dec.nd = 0;                             // not dec = {}, which would clear every digit
    dec.dp = 0;
    dec.limit = detail::decimal::capacity;
    dec.negative = false;
    dec.truncated = false;
    (void)read_digits(text, dec);
    outcome = to_bits(dec, bits);
  }
  if (outcome == bits_outcome::overflow)
    return std::unexpected(error::out_of_range);
  return from_bits(bits);
}

} // namespace vtr::charconv
