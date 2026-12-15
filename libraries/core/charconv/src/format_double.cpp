// `format_double`: the shortest text that reads back to a double (floating.hpp).
//
// The digits: a whole number under 2^53 is its own shortest form (any other candidate
// with fewer significant digits differs by at least 1, more than half the spacing of
// doubles there). Every other double is expanded exactly into the decimal (decimal.hpp),
// with the exact midpoints to its two neighbours, and cut at the first digit where a
// number inside that rounding interval can stop; of the candidates there, the nearest
// (Steele and White's shortest-uniquely-identifying output, as the Go standard library's
// ftoa.go computes it). An even significand's interval includes its ends, since reading
// rounds a tie to even. The layout: `std::to_chars`'s, fixed or scientific, whichever
// is shorter, fixed on a tie.
#include <bit>
#include <cstdint>
#include <vtr/charconv/detail/decimal.hpp>
#include <vtr/charconv/floating.hpp>
#include <vtr/core/panic.hpp>

namespace vtr::charconv {
namespace {

constexpr int mantissa_bits = 52;
constexpr int bias = -1023;
constexpr int min_exponent = bias + 1; // of a normal double, and of every subnormal

// Rounds `d`, the exact value of mant * 2^(exp - 52), to the shortest digits that still
// read back as that double.
void round_shortest(detail::decimal& d, std::uint64_t mant, int exp) noexcept {
  if (mant == 0) {
    d.nd = 0;
    return;
  }
  // Already shortest when its trailing zeros are worth more than the spacing of doubles
  // here: 10^zeros >= 2^(exp - 52) (332 / 100 is a little under log2(10)).
  if (exp > min_exponent && 332 * (d.dp - d.nd) >= 100 * (exp - mantissa_bits))
    return;
  // The midpoint to the next double up...
  detail::decimal upper;
  upper.assign(mant * 2 + 1);
  upper.shift(exp - mantissa_bits - 1);
  // ...and to the next double down, which is half as far at a power of two (the spacing
  // below it halves), except at the smallest exponent.
  std::uint64_t mant_low = 0;
  int exp_low = 0;
  if (mant > std::uint64_t{1} << mantissa_bits || exp == min_exponent) {
    mant_low = mant - 1;
    exp_low = exp;
  } else {
    mant_low = mant * 2 - 1;
    exp_low = exp - 1;
  }
  detail::decimal lower;
  lower.assign(mant_low * 2 + 1);
  lower.shift(exp_low - mantissa_bits - 1);
  const bool inclusive = mant % 2 == 0;
  // Walk the digits of upper; mi and li are the same decimal place in d and in lower.
  // upper_delta: 0 while d and upper agree so far, 1 when upper is d plus one in the last
  // place (so far), 2 when they differ by more.
  int upper_delta = 0;
  for (int ui = 0;; ++ui) {
    const int mi = ui - upper.dp + d.dp;
    if (mi >= d.nd)
      break;
    const int li = ui - upper.dp + lower.dp;
    const int lo = li >= 0 && li < lower.nd ? lower.digits[li] : 0;
    const int m = mi >= 0 ? d.digits[mi] : 0;
    const int u = ui < upper.nd ? upper.digits[ui] : 0;
    // Cutting d here and rounding down stays above lower when they differ by here, or
    // when lower ends here and its end is in the interval.
    const bool ok_down = lo != m || (inclusive && li + 1 == lower.nd);
    if (upper_delta == 0 && m + 1 < u)
      upper_delta = 2;
    else if (upper_delta == 0 && m != u)
      upper_delta = 1;
    else if (upper_delta == 1 && (m != 9 || u != 0))
      upper_delta = 2;
    // Rounding up here stays below upper when they differ by more than one in this place,
    // or upper has digits after it, or upper itself is in the interval.
    const bool ok_up = upper_delta > 0 && (inclusive || upper_delta > 1 || ui + 1 < upper.nd);
    if (ok_down && ok_up) {
      d.round(mi + 1);
      return;
    }
    if (ok_down) {
      d.round_down(mi + 1);
      return;
    }
    if (ok_up) {
      d.round_up(mi + 1);
      return;
    }
  }
}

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

// Writes `digits` (nd of them, value 0.digits * 10^dp) as std::to_chars lays them out.
std::size_t lay_out(bool negative, const std::uint8_t* digits, int nd, int dp, char* out) noexcept {
  char* cursor = out;
  const auto digit = [&](int i) { *cursor++ = static_cast<char>('0' + digits[i]); };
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
  std::uint64_t mant = bits & ((std::uint64_t{1} << mantissa_bits) - 1);
  VTR_ASSERT(biased != 0x7ff); // NaN and infinities: the precondition
  if (biased == 0 && mant == 0) {
    char* p = out.data();
    if (negative)
      *p++ = '-';
    *p++ = '0';
    return static_cast<std::size_t>(p - out.data());
  }
  int exp = biased == 0 ? min_exponent : biased + bias;
  if (biased != 0)
    mant |= std::uint64_t{1} << mantissa_bits;
  // value = mant * 2^(exp - 52)
  const int fraction_bits = mantissa_bits - exp;
  if (exp >= 0 && fraction_bits >= 0 &&
      (mant & ((std::uint64_t{1} << fraction_bits) - 1)) == 0) { // whole, 1 to 2^53 - 1
    std::uint64_t whole = mant >> fraction_bits;
    std::uint8_t reversed[20];
    int n = 0;
    while (whole > 0) {
      reversed[n++] = static_cast<std::uint8_t>(whole % 10);
      whole /= 10;
    }
    const int dp = n;
    int skip = 0; // trailing zeros are not digits
    while (reversed[skip] == 0)
      ++skip;
    std::uint8_t digits[20];
    int nd = 0;
    for (int i = n - 1; i >= skip; --i)
      digits[nd++] = reversed[i];
    return lay_out(negative, digits, nd, dp, out.data());
  }
  detail::decimal d;
  d.assign(mant);
  d.shift(exp - mantissa_bits);
  round_shortest(d, mant, exp);
  if (d.dp > d.nd && !scientific(d.nd, d.dp)) {
    // A whole number written in full: every text of that length reads back, and
    // std::to_chars picks the exact one (the nearest), so its digits are the value's own.
    d.assign(mant);
    d.shift(exp - mantissa_bits);
  }
  return lay_out(negative, d.digits, d.nd, d.dp, out.data());
}

} // namespace vtr::charconv
