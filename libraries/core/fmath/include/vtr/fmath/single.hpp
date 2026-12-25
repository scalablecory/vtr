// The functions of C's <math.h> for `float`, under C's names.
//
//   vtr::fmath::sinf(angle), powf(level, 2.2f), atan2f(y, x) ...
//
// They calculate with whole numbers of 32 and 64 bits and never with `double`, for chips whose
// hardware has none (a Cortex-M33 or M4). Because nothing is rounded but the result, each has
// the same bits on every processor, whether or not the compiler joins multiplications and
// additions, and in constant evaluation. Not with -ffast-math: the comparisons with 0, with a
// NaN and with subnormal numbers then go wrong.
//
// sqrtf is correctly rounded. The others are within 1 unit in the last place of the exact
// value; the README has what was measured, over every `float` there is for the functions of
// one argument.
//
// No errno, no allocation, no tables but a few coefficients. Special cases are C's (Annex F):
// a NaN for a question without an answer, an infinity for a result that is too large, and the
// sign of zero is kept.
#pragma once

namespace vtr::fmath {

// NaN below 0; keeps -0. The target's instruction at run time where the compiler offers it.
[[nodiscard]] constexpr float sqrtf(float value) noexcept;
[[nodiscard]] constexpr float cbrtf(float value) noexcept;
// The diagonal, without an overflow on the way. An infinite side wins over a NaN.
[[nodiscard]] constexpr float hypotf(float width, float height) noexcept;

[[nodiscard]] constexpr float expf(float value) noexcept;
// exp(value) - 1 and log(1 + value), exact near 0 where the sum would lose the digits.
[[nodiscard]] constexpr float expm1f(float value) noexcept;
[[nodiscard]] constexpr float log1pf(float value) noexcept;
// -infinity at 0, NaN below.
[[nodiscard]] constexpr float logf(float value) noexcept;
// NaN for a base below 0 with an exponent that is not whole. powf(x, 0) and powf(1, y) are 1.
[[nodiscard]] constexpr float powf(float base, float exponent) noexcept;

// Angles in radians, of any size: 1e30f is reduced exactly. NaN for an infinite one.
[[nodiscard]] constexpr float sinf(float angle) noexcept;
[[nodiscard]] constexpr float cosf(float angle) noexcept;
[[nodiscard]] constexpr float tanf(float angle) noexcept;

// NaN outside -1 to 1.
[[nodiscard]] constexpr float asinf(float value) noexcept;
[[nodiscard]] constexpr float acosf(float value) noexcept;
[[nodiscard]] constexpr float atanf(float value) noexcept;
// The angle of the point (width, height), from -pi to pi: C's atan2f(y, x), y first.
[[nodiscard]] constexpr float atan2f(float height, float width) noexcept;

} // namespace vtr::fmath

#include <vtr/fmath/detail/single_impl.hpp> // IWYU pragma: export
