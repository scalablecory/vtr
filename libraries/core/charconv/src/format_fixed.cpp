// `format_fixed`: a double with a given number of fraction digits (floating.hpp).
//
// The double's exact value is expanded into the decimal (decimal.hpp: at most 767
// significant digits, so nothing is dropped) and rounded once at the last fraction digit
// asked for, to nearest with ties to even: a tie can only be the exact value itself, so
// this is glibc's `printf("%.*f")`, which also rounds the exact value.
#include <bit>
#include <cstdint>
#include <string_view>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv {
namespace {

constexpr int mantissa_bits = 52;
constexpr int bias = -1023;
constexpr int min_exponent = bias + 1; // of a normal double, and of every subnormal

// Copies `word` to `out` when it fits; its length, or 0.
std::size_t write_word(std::string_view word, std::span<char> out) noexcept {
  if (word.size() > out.size())
    return 0;
  for (std::size_t i = 0; i < word.size(); ++i)
    out[i] = word[i];
  return word.size();
}

} // namespace

std::size_t format_fixed(double value, int fraction_digits, std::span<char> out) noexcept {
  VTR_ASSERT(fraction_digits >= 0 && fraction_digits <= max_fraction_digits);
  const auto bits = std::bit_cast<std::uint64_t>(value);
  const bool negative = (bits >> 63) != 0;
  const auto biased = static_cast<int>((bits >> mantissa_bits) & 0x7ff);
  std::uint64_t mant = bits & ((std::uint64_t{1} << mantissa_bits) - 1);
  if (biased == 0x7ff) {
    if (mant != 0)
      return write_word(negative ? "-nan" : "nan", out);
    return write_word(negative ? "-inf" : "inf", out);
  }
  detail::decimal dec;
  if (biased != 0 || mant != 0) {
    const int exp = biased == 0 ? min_exponent : biased + bias;
    if (biased != 0)
      mant |= std::uint64_t{1} << mantissa_bits;
    dec.assign(mant); // value = mant * 2^(exp - 52), exactly
    dec.shift(exp - mantissa_bits);
  }
  // Round at the last digit asked for. When that place is above the first digit (the value
  // is under a tenth of it) nothing changes: every digit written is a zero below.
  dec.round(dec.dp + fraction_digits);
  // 0.digits * 10^dp: the integer part is the first dp digits ("0" when dp <= 0).
  const std::size_t integer_digits = dec.dp > 0 ? static_cast<std::size_t>(dec.dp) : 1;
  const std::size_t fraction = static_cast<std::size_t>(fraction_digits);
  const std::size_t length =
      (negative ? 1 : 0) + integer_digits + (fraction > 0 ? 1 + fraction : 0);
  if (length > out.size())
    return 0;
  const auto digit = [&dec](int at) {
    return at >= 0 && at < dec.nd ? static_cast<char>('0' + dec.digits[at]) : '0';
  };
  std::size_t w = 0;
  if (negative)
    out[w++] = '-';
  if (dec.dp <= 0)
    out[w++] = '0';
  for (int i = 0; i < dec.dp; ++i)
    out[w++] = digit(i);
  if (fraction > 0) {
    out[w++] = '.';
    for (int i = 0; i < fraction_digits; ++i)
      out[w++] = digit(dec.dp + i);
  }
  return w;
}

} // namespace vtr::charconv
