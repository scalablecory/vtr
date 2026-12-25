// Powers of ten to 128 bits (detail/powers.hpp).
//
// 10^n and 5^n have the same bits, only their binary exponents differ. 5^n is made from
// two tables: every 27th power to 192 bits, cut off, and 5^0 to 5^26, which fit in 64 bits
// exactly. The product is a little too low, by less than 2^-126 of it for the 192 bits
// that were cut off and the part of the product that is not calculated. That could still
// change the 128th bit; that it does not, for any power, is what the test proves, which
// compares all of them with exact integers (`charconv_exact_oracle`).
#include <array>
#include <bit>
#include <vtr/charconv/detail/powers.hpp>

namespace vtr::charconv::detail {
namespace {

constexpr int coarse_step = 27;    // 5^27 is the largest power of five under 2^64
constexpr int coarse_least = -351; // the first coarse power, 13 steps under 5^0
constexpr int coarse_count = 26;   // up to 5^324, so up to 5^350 with a fine one

// The top 192 bits of a number, the most significant word first and its top bit set.
struct three_words {
  std::uint64_t word[3];
};

// The top 192 bits of 5^n, cut off, by long multiplication or division. A negative power
// is a power of two over 5^-n; cutting off after each division by five gives the same as
// cutting off once at the end. For the compiler only.
consteval three_words power_of_five(int n) {
  constexpr int limbs = 36;     // room for 5^350, or for 192 bits of 5^-351
  std::uint32_t value[limbs]{}; // least significant first
  if (n >= 0) {
    value[0] = 1;
    for (int i = 0; i < n; ++i) {
      std::uint64_t carry = 0;
      for (std::uint32_t& limb : value) {
        carry += std::uint64_t{limb} * 5;
        limb = static_cast<std::uint32_t>(carry);
        carry >>= 32;
      }
    }
  } else {
    value[limbs - 1] = 1;
    for (int i = 0; i < -n; ++i) {
      std::uint64_t rest = 0;
      for (int at = limbs; at-- > 0;) {
        rest = rest << 32 | value[at];
        value[at] = static_cast<std::uint32_t>(rest / 5);
        rest %= 5;
      }
    }
  }
  const auto bit = [&](int at) { return at >= 0 ? value[at / 32] >> (at % 32) & 1 : 0; };
  int top = limbs * 32 - 1;
  while (bit(top) == 0)
    --top;
  three_words out{};
  for (int i = 0; i < 192; ++i)
    out.word[i / 64] = out.word[i / 64] << 1 | bit(top - i);
  return out;
}

constexpr auto coarse = [] consteval {
  std::array<three_words, coarse_count> table{};
  for (int i = 0; i < coarse_count; ++i)
    table[static_cast<std::size_t>(i)] = power_of_five(coarse_least + i * coarse_step);
  return table;
}();

static_assert(coarse_least <= least_power &&
              greatest_power < coarse_least + coarse_count * coarse_step);

} // namespace

constexpr std::array<std::uint64_t, 27> powers_of_five = [] consteval {
  std::array<std::uint64_t, coarse_step> table{};
  std::uint64_t power = 1;
  for (std::uint64_t& entry : table) {
    entry = power;
    power *= 5;
  }
  return table;
}();

two_words power_of_ten(int n) noexcept {
  const auto at = static_cast<unsigned>(n - coarse_least);
  const std::uint64_t (&large)[3] = coarse[at / coarse_step].word;
  std::uint64_t small = powers_of_five[at % coarse_step];
  small <<= std::countl_zero(small);
  // The top three words of the four that large * small has.
  const two_words first = product(large[0], small);
  const two_words second = product(large[1], small);
  const std::uint64_t third = second.low + product(large[2], small).high;
  std::uint64_t middle = second.high + (third < second.low); // cannot wrap: high < 2^64 - 1
  middle += first.low;
  std::uint64_t top = first.high + (middle < first.low);
  if (top >> 63 == 0) { // two numbers of [1/2, 1) make one of [1/4, 1)
    top = top << 1 | middle >> 63;
    middle = middle << 1 | third >> 63;
  }
  return {top, middle};
}

} // namespace vtr::charconv::detail
