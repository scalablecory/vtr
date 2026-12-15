// `to_double`: a JSON number's text as the nearest double (number.hpp).
//
// Short path (Clinger 1990): at most 19 significant digits whose integer is at most 2^53,
// and a decimal exponent within the exactly representable powers of ten (10^0 to 10^22):
// one IEEE multiplication or division of two exact doubles, which rounds correctly.
// Every other number goes through the exact decimal (decimal.hpp): scale it by powers of
// two into [1/2, 1), then take 53 bits rounded to nearest, ties to even.
#include <bit>
#include <cstring>
#include <vtr/json/detail/decimal.hpp>
#include <vtr/json/number.hpp>

namespace vtr::json {
namespace {

// IEEE 754 binary64.
constexpr int mantissa_bits = 52;
constexpr int exponent_bits = 11;
constexpr int bias = -1023;

// 10^0 to 10^22, each exact in binary64.
constexpr double exact_powers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                   1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                   1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// How far to shift so the decimal point moves by at least the given number of digits:
// 2^powers_of_two[n] < 10^n. Past the table, 27 bits (about 8 digits) at a time.
constexpr int powers_of_two[] = {1, 3, 6, 9, 13, 16, 19, 23, 26};
constexpr int max_table_shift = 27;
// The exponent, the count of leading zeros and the count of digits saturate here, so no
// int overflows ("1e99999999999"). Below it every count is exact: a text whose counts
// reach it is over 100 MB, and the README states the limit.
constexpr int exponent_clamp = 100'000'000;

double from_bits(std::uint64_t bits) noexcept { return std::bit_cast<double>(bits); }

// The short path's view of a number: value = significand * 10^exponent when it has at
// most 19 significant digits.
struct parsed {
  std::uint64_t significand = 0; // the first 19 significant digits
  int significant_digits = 0;    // all of them, leading zeros excluded
  int exponent = 0;              // of the significand, as an integer of all the digits
};

// The exponent part of a validated number ("e-12", or empty for none), saturating at
// exponent_clamp.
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
    if (!detail::is_digit(c))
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
    if (dec.nd < detail::decimal::capacity)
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

// The exact decimal to binary64 bits; false when it overflows.
bool to_bits(detail::decimal& dec, std::uint64_t& out_bits) noexcept {
  int exponent = 0;
  std::uint64_t mantissa = 0;
  const std::uint64_t sign = dec.negative ? std::uint64_t{1} << 63 : 0;
  if (dec.nd == 0 || dec.dp < -330) { // zero, or under half the smallest subnormal
    out_bits = sign;
    return true;
  }
  if (dec.dp > 310)
    return false;
  // Scale into [1/2, 1).
  while (dec.dp > 0) {
    const int n = dec.dp >= static_cast<int>(std::size(powers_of_two)) ? max_table_shift
                                                                       : powers_of_two[dec.dp];
    dec.shift(-n);
    exponent += n;
  }
  while (dec.dp < 0 || (dec.dp == 0 && dec.digits[0] < 5)) {
    const int n = -dec.dp >= static_cast<int>(std::size(powers_of_two)) ? max_table_shift
                                                                        : powers_of_two[-dec.dp];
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
    return false;
  dec.shift(1 + mantissa_bits);
  mantissa = dec.rounded_integer();
  if (mantissa == std::uint64_t{2} << mantissa_bits) { // rounding carried out a bit
    mantissa >>= 1;
    ++exponent;
    if (exponent - bias >= max_biased)
      return false;
  }
  if ((mantissa & (std::uint64_t{1} << mantissa_bits)) == 0)
    exponent = bias; // subnormal or zero
  out_bits = sign | (mantissa & ((std::uint64_t{1} << mantissa_bits) - 1)) |
             (static_cast<std::uint64_t>(exponent - bias) << mantissa_bits);
  return true;
}

} // namespace

std::expected<double, error> to_double(std::string_view text) noexcept {
  const detail::number_extent extent = detail::scan_number(text);
  if (extent.end == 0 || extent.end != text.size())
    return std::unexpected(error::invalid_number);
  detail::decimal dec;
  const parsed p = read_digits(text, dec);
  double value = 0;
  if (short_path(p, dec.negative, value))
    return value;
  std::uint64_t bits = 0;
  if (!to_bits(dec, bits))
    return std::unexpected(error::out_of_range);
  return from_bits(bits);
}

} // namespace vtr::json
