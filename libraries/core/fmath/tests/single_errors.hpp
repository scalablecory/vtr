// How far single.hpp's functions are from the exact value, for fmath_single_test (a sample)
// and fmath_single_all (every float). The reference is the C library's `long double`.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <vtr/fmath/single.hpp>

namespace single_errors {

// In units in the last place of the float nearest to `exact`. Infinite when only one of them is
// a NaN or infinite, or a zero has the wrong sign.
inline double error(float got, long double exact) {
  const auto nearest = static_cast<float>(exact);
  if (std::isnan(nearest) || std::isnan(got))
    return std::isnan(nearest) && std::isnan(got) ? 0 : HUGE_VAL;
  if (std::signbit(got) != std::signbit(nearest))
    return HUGE_VAL;
  if (std::isinf(nearest) || std::isinf(got)) // the largest float may stand for a little more
    return got == nearest ? 0 : HUGE_VAL;
  const float size = std::fabs(nearest);
  const long double unit = size < 0x1p-126f ? 0x1p-149l : std::scalbn(1.0l, std::ilogb(size) - 23);
  return static_cast<double>(std::fabs(got - exact) / unit);
}

struct function {
  const char* name;
  float (*ours)(float);
  long double (*exact)(long double);
};

inline constexpr function functions[] = {
    {"sqrtf", [](float x) { return vtr::fmath::sqrtf(x); },
     [](long double x) { return std::sqrt(x); }},
    {"cbrtf", [](float x) { return vtr::fmath::cbrtf(x); },
     [](long double x) { return std::cbrt(x); }},
    {"expf", [](float x) { return vtr::fmath::expf(x); },
     [](long double x) { return std::exp(x); }},
    {"expm1f", [](float x) { return vtr::fmath::expm1f(x); },
     [](long double x) { return std::expm1(x); }},
    {"logf", [](float x) { return vtr::fmath::logf(x); },
     [](long double x) { return std::log(x); }},
    {"log1pf", [](float x) { return vtr::fmath::log1pf(x); },
     [](long double x) { return std::log1p(x); }},
    {"sinf", [](float x) { return vtr::fmath::sinf(x); },
     [](long double x) { return std::sin(x); }},
    {"cosf", [](float x) { return vtr::fmath::cosf(x); },
     [](long double x) { return std::cos(x); }},
    {"tanf", [](float x) { return vtr::fmath::tanf(x); },
     [](long double x) { return std::tan(x); }},
    {"asinf", [](float x) { return vtr::fmath::asinf(x); },
     [](long double x) { return std::asin(x); }},
    {"acosf", [](float x) { return vtr::fmath::acosf(x); },
     [](long double x) { return std::acos(x); }},
    {"atanf", [](float x) { return vtr::fmath::atanf(x); },
     [](long double x) { return std::atan(x); }},
};

struct worst {
  double error = 0;
  std::uint32_t at = 0;
};

// Over the floats with the bits `first`, first + step, ... below `end`.
inline worst scan(const function& f, std::uint64_t first, std::uint64_t end, std::uint64_t step) {
  worst found;
  for (std::uint64_t bits = first; bits < end; bits += step) {
    const auto x = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
    const double off = error(f.ours(x), f.exact(x));
    if (off > found.error)
      found = {off, static_cast<std::uint32_t>(bits)};
  }
  return found;
}

} // namespace single_errors
