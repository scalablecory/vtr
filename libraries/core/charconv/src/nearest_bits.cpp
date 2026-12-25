// `nearest_bits`: Lemire's method (detail/powers.hpp).
//
// The digits, shifted up to 64 bits, times the top 64 bits of the power of ten hold the
// significand and a few bits more. Those decide the rounding, except when the bits after
// them are all ones, where the part of the power that was left out could carry: then 64
// bits more of it are multiplied in. Lemire's paper shows that this is enough for every
// number of up to 64 bits (and N. Mushtak and D. Lemire, "Fast number parsing without
// fallback", 2022, that no case is left undecided).
#include <bit>
#include <vtr/charconv/detail/powers.hpp>

namespace vtr::charconv::detail {

std::uint64_t nearest_bits(std::uint64_t digits, int exponent, binary_format format) noexcept {
  const std::uint64_t infinity = static_cast<std::uint64_t>(format.infinity_exponent)
                                 << format.fraction_bits;
  // Under 2^64 * 10^-343 is under half the least number of a double; 10^309 is over the
  // largest.
  if (digits == 0 || exponent < least_power)
    return 0;
  if (exponent > 308)
    return infinity;
  const int zeros = std::countl_zero(digits);
  const std::uint64_t full = digits << zeros;
  two_words power = power_of_ten(exponent);
  if (exponent < 0 && ++power.low == 0)
    ++power.high;
  two_words value = product(full, power.high);
  const std::uint64_t undecided = ~std::uint64_t{0} >> (format.fraction_bits + 3);
  if ((value.high & undecided) == undecided) {
    const std::uint64_t more = product(full, power.low).high;
    value.low += more;
    value.high += value.low < more ? 1 : 0;
  }
  // The significand and one bit for the rounding, from the first bit that is set.
  const int top = static_cast<int>(value.high >> 63);
  const int shift = top + 64 - format.fraction_bits - 3;
  std::uint64_t significand = value.high >> shift;
  int stored_exponent = first_bit_of_power(exponent) + 63 + top - zeros - format.least_exponent + 1;
  if (stored_exponent <= 0) { // subnormal: fewer bits, and no tie that is exact
    const int fewer = 1 - stored_exponent;
    if (fewer >= 64)
      return 0;
    significand >>= fewer;
    // One that rounds up to the least normal number has its bits already.
    return (significand >> 1) + (significand & 1);
  }
  // Exactly in the middle between two numbers: to the even one. Only small powers can give
  // that. An odd number m of 25 bits or more (a float's middle; a double's has 54) is
  // digits * 5^n for n up to 23 at most, and m * 5^n is under 2^64 for n up to 17.
  if (value.low <= 1 && exponent >= -17 && exponent <= 23 && (significand & 3) == 1 &&
      significand << shift == value.high)
    --significand;
  significand = (significand >> 1) + (significand & 1);
  if (stored_exponent >= format.infinity_exponent)
    return infinity;
  // The significand's first bit is not stored: it adds one to an exponent one too low. When
  // rounding made one bit more it adds two, and after the largest number comes the infinity.
  return (static_cast<std::uint64_t>(stored_exponent - 1) << format.fraction_bits) + significand;
}

} // namespace vtr::charconv::detail
