// The parts that both directions of a floating-point conversion share: powers of ten to
// 128 bits, the shortest digits of a binary number, and the binary number nearest to up
// to nineteen digits. Not part of the API.
//
// Sources: R. Giulietti, "The Schubfach way to render doubles" (2020), and D. Lemire,
// "Number parsing at a gigabyte per second" (2021), written here from the papers. Both
// need the top 128 bits of a power of ten. A full table of them has about 10 KB; here a
// table of 840 bytes (`src/powers.cpp`) makes each one with three multiplications.
#pragma once

#include <array>
#include <cstdint>

namespace vtr::charconv::detail {

// A 128-bit number, or a product of two 64-bit ones.
struct two_words {
  std::uint64_t high = 0;
  std::uint64_t low = 0;
};

constexpr two_words product(std::uint64_t a, std::uint64_t b) noexcept {
#ifdef __SIZEOF_INT128__
  __extension__ using uint128 = unsigned __int128;
  const uint128 full = static_cast<uint128>(a) * b;
  return {static_cast<std::uint64_t>(full >> 64), static_cast<std::uint64_t>(full)};
#else
  constexpr std::uint64_t half = 0xffffffff;
  const std::uint64_t low = (a & half) * (b & half);
  const std::uint64_t cross_1 = (a & half) * (b >> 32);
  const std::uint64_t cross_2 = (a >> 32) * (b & half);
  const std::uint64_t middle = (low >> 32) + (cross_1 & half) + (cross_2 & half);
  return {(a >> 32) * (b >> 32) + (cross_1 >> 32) + (cross_2 >> 32) + (middle >> 32),
          middle << 32 | (low & half)};
#endif
}

// 5^0 to 5^26, each exact; the first 23 are exact in binary64 too.
extern const std::array<std::uint64_t, 27> powers_of_five;

// The powers `power_of_ten` has: every one that a double or a float can need.
inline constexpr int least_power = -342;
inline constexpr int greatest_power = 342;

// The top 128 bits of 10^n, the first bit set and the rest cut off. Exact for n from 0 to
// 55; for any other n the true value is higher, by less than one in the last bit.
// Precondition: least_power <= n <= greatest_power.
two_words power_of_ten(int n) noexcept;
constexpr bool is_exact_power(int n) noexcept { return n >= 0 && n <= 55; }

// The binary exponent of 10^n's first bit: floor(n * log2(10)), for |n| up to 1233.
constexpr int first_bit_of_power(int n) noexcept { return (n * 1741647) >> 19; }

// digits * 10^exponent; the last digit is not 0.
struct decimal_digits {
  std::uint64_t digits = 0;
  int exponent = 0;
};

// The shortest digits that lie closer to `significand` * 2^`exponent` than to its
// neighbours in a binary format (on the border when the significand is even, which reading
// rounds to), and of the shortest ones the nearest. `narrow_below`: the next smaller
// number is only half as far away, as below a power of two. The significand is not 0 and
// under 2^53, the exponent from -1074 to 971.
decimal_digits shortest_digits(std::uint64_t significand, int exponent, bool narrow_below) noexcept;

// An IEEE 754 binary format.
struct binary_format {
  int fraction_bits;     // that are stored
  int least_exponent;    // of a normal number
  int infinity_exponent; // the stored exponent of the infinities
};
inline constexpr binary_format binary64{52, -1022, 2047};
inline constexpr binary_format binary32{23, -126, 255};

// The bits of digits * 10^exponent rounded to the nearest number of `format`, ties to
// even, without a sign. A magnitude past the largest finite one gives an infinity's bits.
std::uint64_t nearest_bits(std::uint64_t digits, int exponent, binary_format format) noexcept;

} // namespace vtr::charconv::detail
