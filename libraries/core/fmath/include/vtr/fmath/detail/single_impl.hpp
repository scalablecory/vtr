// The bodies of single.hpp's functions. A `float` is taken apart into a whole number and a
// power of two, everything after that is whole-number arithmetic with 32 bits or more of the
// result right, and to_float rounds once at the end.
//
// "In units of 2^-n" says what 1 stands for in a whole number.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vtr/fmath/detail/single_tables.hpp>
#include <vtr/fmath/single.hpp>
#include <vtr/fmath/sqrt.hpp> // which square roots are instructions

#if defined(VTR_FMATH_SQRT_SSE2)
#include <emmintrin.h>
#endif

namespace vtr::fmath::detail::single {

inline constexpr float no_number = std::bit_cast<float>(std::uint32_t{0x7fc00000});
inline constexpr float infinite = std::bit_cast<float>(std::uint32_t{0x7f800000});

constexpr std::uint32_t magnitude_bits(float x) noexcept {
  return std::bit_cast<std::uint32_t>(x) & 0x7fffffff;
}
constexpr bool is_negative(float x) noexcept {
  return (std::bit_cast<std::uint32_t>(x) >> 31) != 0;
}
constexpr bool is_nan(float x) noexcept { return magnitude_bits(x) > 0x7f800000; }
constexpr bool is_infinite(float x) noexcept { return magnitude_bits(x) == 0x7f800000; }
constexpr float with_sign(bool negative, float magnitude) noexcept {
  return negative ? -magnitude : magnitude;
}

// A positive number: mantissa * 2^exponent, the mantissa's highest bit set.
struct parts {
  std::uint32_t mantissa;
  int exponent;
};

// The magnitude of a finite x that is not 0. Its mantissa ends in eight zero bits.
constexpr parts split(float x) noexcept {
  const std::uint32_t bits = magnitude_bits(x);
  if (bits < 0x800000) { // subnormal
    const int zeros = std::countl_zero(bits);
    return {bits << zeros, -149 - zeros};
  }
  return {(bits << 8) | 0x80000000, static_cast<int>(bits >> 23) - 158};
}

// A number that is not negative: whole * 2^exponent.
struct scaled {
  std::uint64_t whole;
  int exponent;
};

// The highest 32 bits of a number that is not 0; what is below them is cut off.
constexpr parts leading(scaled x) noexcept {
  const int zeros = std::countl_zero(x.whole);
  return {static_cast<std::uint32_t>((x.whole << zeros) >> 32), x.exponent + 32 - zeros};
}

// The nearest float, to even in the middle; a subnormal or an infinite one as well.
constexpr float to_float(bool negative, scaled x) noexcept {
  const std::uint32_t sign = negative ? 0x80000000 : 0;
  if (x.whole == 0)
    return std::bit_cast<float>(sign);
  const int highest = x.exponent + 63 - std::countl_zero(x.whole); // the power of its first bit
  if (highest > 127)
    return std::bit_cast<float>(sign | 0x7f800000);
  const bool subnormal = highest < -126;
  const int last = subnormal ? -149 : highest - 23; // the power of the last bit that stays
  const int dropped = last - x.exponent;            // bits below it
  std::uint64_t kept = 0;
  if (dropped <= 0) {
    kept = x.whole << -dropped;
  } else if (dropped < 64) {
    const std::uint64_t half = std::uint64_t{1} << (dropped - 1);
    const std::uint64_t rest = x.whole & (2 * half - 1);
    kept = x.whole >> dropped;
    if (rest > half || (rest == half && (kept & 1) != 0))
      ++kept;
  } // what drops 64 bits or more is below half of the smallest float: callers keep a bit free
  // The sum lets a carry out of the mantissa raise the exponent.
  const std::uint32_t exponent = subnormal ? 0 : static_cast<std::uint32_t>(highest + 126) << 23;
  return std::bit_cast<float>(sign | (exponent + static_cast<std::uint32_t>(kept)));
}

// The upper 64 bits of a product, for processors without that instruction.
constexpr std::uint64_t multiply_high(std::uint64_t a, std::uint64_t b) noexcept {
  const std::uint64_t a0 = a & 0xffffffff, a1 = a >> 32, b0 = b & 0xffffffff, b1 = b >> 32;
  const std::uint64_t middle = a1 * b0 + ((a0 * b0) >> 32); // cannot overflow
  const std::uint64_t other = a0 * b1 + (middle & 0xffffffff);
  return a1 * b1 + (middle >> 32) + (other >> 32);
}
// The product of 64 and 32 bits, without its lowest 32.
constexpr std::uint64_t multiply_high(std::uint64_t a, std::uint32_t b) noexcept {
  return (a >> 32) * b + (((a & 0xffffffff) * b) >> 32);
}

// A polynomial in x, which is in units of 2^-31 and at most 1. The value has the unit of the
// coefficients, which stay below 2^31 in sum.
template <std::size_t Terms>
constexpr std::int64_t polynomial(const std::int32_t (&coefficients)[Terms],
                                  std::int64_t x) noexcept {
  std::int64_t sum = coefficients[Terms - 1];
  for (std::size_t k = Terms - 1; k-- > 0;)
    sum = coefficients[k] + ((sum * x) >> 31);
  return sum;
}

// value >> bits, and 0 when nothing is left.
constexpr std::uint64_t shift_out(std::uint64_t value, int bits) noexcept {
  return bits > 63 ? 0 : value >> bits;
}

// The square root of a number of 64 bits, rounded down, bit by bit.
struct whole_root {
  std::uint32_t root;
  bool exact;
};
constexpr whole_root square_root(std::uint64_t value) noexcept {
  std::uint64_t rest = value, root = 0;
  for (std::uint64_t bit = std::uint64_t{1} << 62; bit != 0; bit >>= 2) {
    const std::uint64_t next = root + bit;
    root >>= 1;
    if (rest >= next) {
      rest -= next;
      root += bit;
    }
  }
  return {static_cast<std::uint32_t>(root), rest == 0};
}

// The square root, with 32 bits right, of a square that is not 0.
constexpr parts root_of(scaled square) noexcept { // its exponent is even
  const int zeros = std::countl_zero(square.whole) & ~1;
  return {square_root(square.whole << zeros).root, (square.exponent - zeros) / 2};
}

// 2^power, the power in units of 2^-32.
constexpr scaled power_of_two(std::int64_t power) noexcept {
  const std::int64_t fraction = (power & 0xffffffff) >> 1; // in units of 2^-31
  const std::int64_t above_one = fraction * polynomial(exp2_quotient, fraction);
  return {(std::uint64_t{1} << 62) + static_cast<std::uint64_t>(above_one),
          static_cast<int>(power >> 32) - 62};
}

// x * log2(e) in units of 2^-32, for |x| < 128.
constexpr std::int64_t as_power_of_two(float x) noexcept {
  const parts p = split(x);
  // 24 bits times the first 40 of log2(e), in units of 2^-39.
  const std::uint64_t product = std::uint64_t{p.mantissa >> 8} * (log2_e >> 24);
  const auto power = static_cast<std::int64_t>(shift_out(product, -1 - p.exponent));
  return is_negative(x) ? -power : power;
}

// log(1 + f) / f in units of 2^-62; f is in units of 2^-32, and 1 + f from sqrt(1/2) to sqrt(2).
constexpr std::uint64_t log1p_quotient(std::int64_t f) noexcept {
  const auto size = static_cast<std::uint64_t>(f < 0 ? -f : f);
  const auto rest = static_cast<std::uint32_t>(polynomial(log1p_rest, f >> 1));
  const std::uint64_t cubic = multiply_high(size * size, rest); // f^2 * rest, by 2^-64
  // 1 - f / 2 + cubic
  return (std::uint64_t{1} << 62) - static_cast<std::uint64_t>(f << 29) + (cubic >> 2);
}

struct logarithm {
  bool negative;
  scaled size;
};
// The natural logarithm, with 36 bits right, also of a number next to 1.
constexpr logarithm natural_log(parts x) noexcept {
  int twos = x.exponent + 31;
  std::int64_t f = 0;            // x = 2^twos * (1 + f), in units of 2^-32
  if (x.mantissa > 0xb504f333) { // sqrt(2)
    ++twos;
    f = std::int64_t{x.mantissa} - (std::int64_t{1} << 32);
  } else {
    f = (std::int64_t{x.mantissa} - (std::int64_t{1} << 31)) * 2;
  }
  const auto size = static_cast<std::uint32_t>(f < 0 ? -f : f);
  const std::uint64_t near = multiply_high(log1p_quotient(f), size); // by 2^-62
  if (twos == 0)
    return {f < 0, {near, -62}};
  const auto small = static_cast<std::int64_t>(near >> 6);
  const std::int64_t sum = twos * ln2 + (f < 0 ? -small : small);
  return {sum < 0, {static_cast<std::uint64_t>(sum < 0 ? -sum : sum), -56}};
}

// An angle: `quarters` quarter turns, and of one more the part `rest`, at most 1/2, back from
// there if `back`.
struct turned {
  unsigned quarters;
  bool back;
  parts rest;
};
// The angle |x|, for a finite x that is not 0.
constexpr turned reduce(float x) noexcept {
  const parts p = split(x);
  if (magnitude_bits(x) < 0x3f490fdb) // pi / 4
    return {0, false, leading({std::uint64_t{p.mantissa} * two_over_pi, p.exponent - 32})};
  // x * 2/pi modulo 4, in units of 2^-62: of the 96 bits of 2/pi that begin where the product
  // is a multiple of 4 no more. The error is below 2^-70 * 4, and no float is nearer to a
  // whole quarter than about 2^-29.
  const std::uint32_t mantissa = p.mantissa >> 8;
  const auto first = static_cast<unsigned>(p.exponent + 38);
  const auto word = [first](unsigned index) -> std::uint64_t {
    const std::uint64_t pair = (std::uint64_t{two_over_pi_bits[first / 32 + index]} << 32) |
                               two_over_pi_bits[first / 32 + index + 1];
    return (pair << (first % 32)) >> 32;
  };
  const std::uint64_t product =
      ((mantissa * word(0)) << 32) + mantissa * word(1) + ((mantissa * word(2)) >> 32);
  const std::uint64_t quarters = (product + (std::uint64_t{1} << 61)) >> 62;
  const auto rest = static_cast<std::int64_t>(product - (quarters << 62));
  return {static_cast<unsigned>(quarters), rest < 0,
          leading({static_cast<std::uint64_t>(rest < 0 ? -rest : rest), -62})};
}

// The square, in units of 2^-31, of a number that is at most 1.
constexpr std::int64_t square(parts x) noexcept {
  const std::uint64_t product = std::uint64_t{x.mantissa} * x.mantissa;
  return static_cast<std::int64_t>(shift_out(product, -31 - 2 * x.exponent));
}
constexpr scaled sine_of(parts part) noexcept {
  const auto quotient = static_cast<std::uint64_t>(polynomial(sine_quotient, square(part)));
  return {part.mantissa * quotient, part.exponent - 30};
}
constexpr scaled cosine_of(parts part) noexcept {
  return {static_cast<std::uint64_t>(polynomial(cosine_by_square, square(part))), -30};
}

// a / b, with 32 bits right.
constexpr scaled divide(parts a, parts b) noexcept {
  return {(std::uint64_t{a.mantissa} << 32) / b.mantissa, a.exponent - b.exponent - 32};
}

// The angle of the point (x, y), both positive; `left` puts it at (-x, y).
constexpr scaled angle(parts y, parts x, bool left) noexcept {
  const bool steep =
      y.exponent > x.exponent || (y.exponent == x.exponent && y.mantissa > x.mantissa);
  const scaled slope = steep ? divide(x, y) : divide(y, x); // at most 1
  // The square of 32 of its at most 33 bits.
  const std::uint64_t half = slope.whole >> 1;
  const auto squared = static_cast<std::int64_t>(shift_out(half * half, -33 - 2 * slope.exponent));
  const auto quotient = static_cast<std::uint64_t>(polynomial(arctangent_quotient, squared));
  const scaled flat{slope.whole * quotient, slope.exponent - 30};
  if (!steep && !left)
    return flat;
  const std::uint64_t part = shift_out(flat.whole, -61 - flat.exponent); // in units of 2^-61
  const std::uint64_t whole = steep ? pi / 2 - part : part;
  return {left ? pi - whole : whole, -61};
}
constexpr float quarters_of_pi(bool negative, unsigned count) noexcept {
  return to_float(negative, {pi / 4 * count, -61});
}
// sqrt(1 - x^2) for x between 0 and 1, with 32 bits right also next to 1.
constexpr parts other_side(parts x) noexcept {
  const std::uint64_t side = shift_out(x.mantissa, -31 - x.exponent); // in units of 2^-31
  constexpr std::uint64_t one = std::uint64_t{1} << 31;
  return root_of({(one - side) * (one + side), -62});
}

constexpr bool is_whole(float x) noexcept { // x is finite
  return magnitude_bits(x) >= 0x4b000000 || static_cast<float>(static_cast<std::int32_t>(x)) == x;
}
constexpr bool is_odd(float x) noexcept { // x is whole
  return magnitude_bits(x) < 0x4b800000 && (static_cast<std::int32_t>(x) & 1) != 0;
}

} // namespace vtr::fmath::detail::single

namespace vtr::fmath {

constexpr float sqrtf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || value == 0)
    return value;
  if (value < 0)
    return no_number;
  if (is_infinite(value))
    return value;
#if defined(__SSE2__) || (defined(__ARM_FP) && (__ARM_FP & 4) != 0) ||                             \
    (defined(__riscv_flen) && __riscv_flen >= 32)
#if __has_builtin(__builtin_elementwise_sqrt)
  if !consteval {
    return __builtin_elementwise_sqrt(value);
  }
#elif defined(VTR_FMATH_SQRT_SSE2)
  if !consteval {
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(value)));
  }
#endif
#endif
  const parts p = split(value);
  const int shift = (p.exponent & 1) != 0 ? 31 : 32; // makes the exponent even
  const whole_root found = square_root(std::uint64_t{p.mantissa} << shift);
  // One bit more says that there is a rest, so that to_float rounds the exact root.
  return to_float(false, {(std::uint64_t{found.root} << 1) | (found.exact ? 0 : 1),
                          (p.exponent - shift) / 2 - 1});
}

constexpr float cbrtf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || is_infinite(value) || value == 0)
    return value;
  const parts p = split(value);
  const int twos = p.exponent + 31 + 3 * 64; // not negative
  const std::int64_t above_one = p.mantissa & 0x7fffffff;
  const auto more =
      static_cast<std::uint64_t>(above_one * polynomial(cube_root_quotient, above_one)) >> 32;
  const std::uint64_t root = (std::uint64_t{1} << 31) + more; // in units of 2^-31
  return to_float(is_negative(value), {root * cube_roots_of_1_2_4[twos % 3], twos / 3 - 64 - 62});
}

constexpr float hypotf(float x, float y) noexcept {
  using namespace detail::single;
  if (is_infinite(x) || is_infinite(y))
    return infinite;
  if (is_nan(x) || is_nan(y))
    return no_number;
  const bool x_is_longer = magnitude_bits(x) > magnitude_bits(y);
  const float longer = x_is_longer ? x : y, shorter = x_is_longer ? y : x;
  if (shorter == 0)
    return with_sign(is_negative(longer), longer);
  const parts a = split(longer), b = split(shorter);
  const std::uint64_t a_side = a.mantissa >> 1;
  const std::uint64_t b_side = shift_out(b.mantissa >> 1, a.exponent - b.exponent);
  const parts root = root_of({a_side * a_side + b_side * b_side, 0});
  return to_float(false, {root.mantissa, root.exponent + a.exponent + 1});
}

constexpr float expf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value))
    return value;
  if (value == 0)
    return 1.0f;
  if (magnitude_bits(value) >= 0x43000000) // 128
    return value < 0 ? 0.0f : infinite;
  return to_float(false, power_of_two(as_power_of_two(value)));
}

constexpr float expm1f(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || value == 0)
    return value;
  if (magnitude_bits(value) >= 0x43000000) // 128
    return value < 0 ? -1.0f : infinite;
  const std::int64_t power = as_power_of_two(value);
  if (magnitude_bits(value) < 0x3f000000) { // 1/2
    const parts p = split(value);
    const std::uint64_t product = multiply_high(log2_e, p.mantissa); // in units of 2^-31
    const auto quotient = static_cast<std::uint64_t>(polynomial(exp2_quotient, power >> 1));
    return to_float(value < 0, {(product >> 32) * quotient, p.exponent + 32 - 31 - 31});
  }
  const scaled whole = power_of_two(power);
  constexpr std::uint64_t one = std::uint64_t{1} << 62;
  if (value < 0)
    return to_float(true, {one - shift_out(whole.whole, -62 - whole.exponent), -62});
  if (whole.exponent > 0)
    return to_float(false, whole); // 1 is too small to matter
  return to_float(false, {whole.whole - (one >> (whole.exponent + 62)), whole.exponent});
}

constexpr float logf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value))
    return value;
  if (value == 0)
    return -infinite;
  if (value < 0)
    return no_number;
  if (is_infinite(value))
    return value;
  const logarithm result = natural_log(split(value));
  return to_float(result.negative, result.size);
}

constexpr float log1pf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || value == 0)
    return value;
  if (value <= -1)
    return value == -1 ? -infinite : no_number;
  if (is_infinite(value))
    return value;
  const parts p = split(value);
  if (magnitude_bits(value) < 0x3e800000) { // 1/4
    // In units of 2^-32, for the quotient; the exact value is the factor.
    const auto f = static_cast<std::int64_t>(shift_out(p.mantissa, -32 - p.exponent));
    const std::uint64_t quotient = log1p_quotient(value < 0 ? -f : f);
    return to_float(value < 0, {multiply_high(quotient, p.mantissa), p.exponent - 30});
  }
  logarithm result{};
  if (p.exponent >= 5) { // from 2^36 on, 1 is too small to matter
    result = natural_log(p);
  } else { // in units of 2^-26, which every value here is a multiple of
    const std::uint64_t size = std::uint64_t{p.mantissa >> 8} << (p.exponent + 34);
    constexpr std::uint64_t one = std::uint64_t{1} << 26;
    result = natural_log(leading({value < 0 ? one - size : one + size, -26}));
  }
  return to_float(result.negative, result.size);
}

constexpr float powf(float base, float exponent) noexcept {
  using namespace detail::single;
  if (exponent == 0 || base == 1)
    return 1.0f;
  if (is_nan(base) || is_nan(exponent))
    return no_number;
  if (is_infinite(exponent)) {
    if (base == -1)
      return 1.0f;
    const bool below_one = magnitude_bits(base) < 0x3f800000;
    return below_one == (exponent < 0) ? infinite : 0.0f;
  }
  const bool whole = is_whole(exponent);
  const bool negative = is_negative(base) && whole && is_odd(exponent);
  if (base == 0 || is_infinite(base))
    return with_sign(negative, (base == 0) == (exponent < 0) ? infinite : 0.0f);
  if (base < 0 && !whole)
    return no_number;
  const logarithm log = natural_log(split(base));
  if (log.size.whole == 0) // of -1
    return with_sign(negative, 1.0f);
  // log2(base) * exponent. 40 bits of the first times 24 of the second.
  const int zeros = std::countl_zero(log.size.whole);
  const std::uint64_t log2_base = multiply_high(log.size.whole << zeros, detail::single::log2_e);
  const parts times = split(exponent);
  const std::uint64_t product = (log2_base >> 24) * (times.mantissa >> 8);
  const int scale = log.size.exponent - zeros + 1 + 24 + times.exponent + 8;
  const bool down = log.negative != (exponent < 0);
  if (63 - std::countl_zero(product) + scale >= 8) // 2^256 or 2^-256
    return with_sign(negative, down ? 0.0f : inf);
  const auto power = static_cast<std::int64_t>(shift_out(product, -32 - scale));
  return to_float(negative, power_of_two(down ? -power : power));
}

constexpr float sinf(float angle) noexcept {
  using namespace detail::single;
  if (is_nan(angle) || angle == 0)
    return angle;
  if (is_infinite(angle))
    return no_number;
  const turned t = reduce(angle);
  const bool negative = is_negative(angle) != ((t.quarters & 2) != 0);
  if ((t.quarters & 1) != 0)
    return to_float(negative, cosine_of(t.rest));
  return to_float(negative != t.back, sine_of(t.rest));
}

constexpr float cosf(float angle) noexcept {
  using namespace detail::single;
  if (is_nan(angle))
    return angle;
  if (is_infinite(angle))
    return no_number;
  if (angle == 0)
    return 1.0f;
  const turned t = reduce(angle);
  const bool negative = (t.quarters & 2) != 0;
  if ((t.quarters & 1) != 0)
    return to_float(negative == t.back, sine_of(t.rest));
  return to_float(negative, cosine_of(t.rest));
}

constexpr float tanf(float angle) noexcept {
  using namespace detail::single;
  if (is_nan(angle) || angle == 0)
    return angle;
  if (is_infinite(angle))
    return no_number;
  const turned t = reduce(angle);
  const bool negative = is_negative(angle) != t.back;
  const parts sine = leading(sine_of(t.rest)), cosine = leading(cosine_of(t.rest));
  if ((t.quarters & 1) != 0) // -1 / tan of the rest
    return to_float(!negative, divide(cosine, sine));
  return to_float(negative, divide(sine, cosine));
}

constexpr float atanf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || value == 0)
    return value;
  if (is_infinite(value))
    return quarters_of_pi(value < 0, 2);
  return to_float(value < 0, angle(split(value), {0x80000000, -31}, false));
}

constexpr float atan2f(float y, float x) noexcept {
  using namespace detail::single;
  if (is_nan(y) || is_nan(x))
    return no_number;
  const bool down = is_negative(y), left = is_negative(x);
  if (is_infinite(x)) {
    if (is_infinite(y))
      return quarters_of_pi(down, left ? 3 : 1);
    return left ? quarters_of_pi(down, 4) : with_sign(down, 0.0f);
  }
  if (y == 0)
    return left ? quarters_of_pi(down, 4) : y;
  if (is_infinite(y) || x == 0)
    return quarters_of_pi(down, 2);
  return to_float(down, angle(split(y), split(x), left));
}

constexpr float asinf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value) || value == 0)
    return value;
  const std::uint32_t bits = magnitude_bits(value);
  if (bits >= 0x3f800000) // 1
    return bits == 0x3f800000 ? quarters_of_pi(value < 0, 2) : no_number;
  const parts side = split(value);
  return to_float(value < 0, angle(side, other_side(side), false));
}

constexpr float acosf(float value) noexcept {
  using namespace detail::single;
  if (is_nan(value))
    return value;
  if (value == 0)
    return quarters_of_pi(false, 2);
  const std::uint32_t bits = magnitude_bits(value);
  if (bits >= 0x3f800000) { // 1
    if (bits != 0x3f800000)
      return no_number;
    return value < 0 ? quarters_of_pi(false, 4) : 0.0f;
  }
  const parts side = split(value);
  return to_float(false, angle(other_side(side), side, value < 0));
}

} // namespace vtr::fmath
