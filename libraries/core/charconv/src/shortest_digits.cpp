// `shortest_digits`: Giulietti's Schubfach (detail/powers.hpp).
//
// With 10^k at most as large as the interval of numbers that read as the value, a multiple
// of 10^k lies inside it, and at most one of 10^(k + 1). So the interval's ends and the
// value are scaled by 10^-k, times four so that the ends and the middle between two
// multiples are whole, and compared as integers. The scaled numbers are not calculated
// exactly but "rounded to odd": the last bit says that something was cut off, and is all
// that a comparison with a whole number needs. The paper proves that 128 bits of the power
// are enough, if the power is rounded up.
#include <vtr/charconv/detail/powers.hpp>

namespace vtr::charconv::detail {
namespace {

// value * power / 2^128, rounded to odd.
std::uint64_t scaled(two_words power, std::uint64_t value) noexcept {
  const two_words top = product(power.high, value);
  const std::uint64_t rest = top.low + product(power.low, value).high;
  // A rest of one is within the error of the rounded power: not a remainder.
  return (top.high + (rest < top.low)) | (rest > 1);
}

} // namespace

decimal_digits shortest_digits(std::uint64_t significand, int exponent,
                               bool narrow_below) noexcept {
  // k = floor(log10 of the interval's length): 2^exponent, or 3/4 of it.
  const int k = (exponent * 1262611 - (narrow_below ? 524031 : 0)) >> 22;
  const int shift = exponent + first_bit_of_power(-k) + 1; // 1 to 4
  two_words power = power_of_ten(-k);
  if (!is_exact_power(-k) && ++power.low == 0)
    ++power.high;
  const std::uint64_t odd = significand & 1; // the ends belong to an even significand only
  const std::uint64_t four = 4 * significand;
  const std::uint64_t low = scaled(power, (four - (narrow_below ? 1 : 2)) << shift) + odd;
  const std::uint64_t value = scaled(power, four << shift);
  const std::uint64_t high = scaled(power, (four + 2) << shift) - odd;
  decimal_digits out{value / 4, k};
  const std::uint64_t tens = out.digits / 10;
  const bool ten_below = low <= 40 * tens;
  const bool ten_above = 40 * (tens + 1) <= high;
  if (tens != 0 && ten_below != ten_above) { // one digit fewer
    out = {tens + (ten_above ? 1 : 0), k + 1};
  } else {
    const bool below = low <= 4 * out.digits;
    const bool above = 4 * (out.digits + 1) <= high;
    const std::uint64_t middle = 4 * out.digits + 2;
    if (below != above)
      out.digits += above ? 1 : 0;
    else // both read back: the nearer one, and from the middle the even one
      out.digits += value > middle || (value == middle && (out.digits & 1) != 0) ? 1 : 0;
  }
  while (out.digits % 10 == 0) {
    out.digits /= 10;
    ++out.exponent;
  }
  return out;
}

} // namespace vtr::charconv::detail
