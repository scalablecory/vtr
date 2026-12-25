// single.hpp against the C library's `long double`: a sample of all floats for the functions of
// one argument (fmath_single_all has every one), pairs at random for the others, and each
// special value with each.
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/fmath/single.hpp>
#include <vtr/testing/testing.hpp>

#include "single_errors.hpp"

using single_errors::error;

namespace {

struct random_bits {
  std::uint64_t state;
  std::uint32_t next() noexcept { // Knuth's MMIX generator
    state = state * 6364136223846793005u + 1442695040888963407u;
    return static_cast<std::uint32_t>(state >> 32);
  }
  float any() noexcept { return std::bit_cast<float>(next()); }
  // Of either sign, its exponent from -span to span.
  float near_one(int span) noexcept {
    const float size = 1.0f + static_cast<float>(next() >> 9) * 0x1p-23f;
    const int power = static_cast<int>(next() % static_cast<unsigned>(2 * span + 1)) - span;
    return std::ldexp((next() & 1) != 0 ? -size : size, power);
  }
};

constexpr float inf = std::numeric_limits<float>::infinity();
constexpr float no_number = std::numeric_limits<float>::quiet_NaN();
constexpr float specials[] = {
    0.0f,    0x1p-149f,  0x1.fffffcp-127f, 0x1p-126f, 0x1p-30f, 0.5f,
    0.75f,   1.0f,       0x1.fffffep-1f,   1.5f,      2.0f,     3.0f,
    0x1p23f, 8388609.0f, 0x1p24f,          0x1p31f,   0x1p100f, 0x1.fffffep127f,
    inf,     no_number};

struct pair_function {
  const char* name;
  float (*ours)(float, float);
  long double (*exact)(long double, long double);
};
constexpr pair_function pair_functions[] = {
    {"powf", [](float x, float y) { return vtr::fmath::powf(x, y); },
     [](long double x, long double y) { return std::pow(x, y); }},
    {"atan2f", [](float y, float x) { return vtr::fmath::atan2f(y, x); },
     [](long double y, long double x) { return std::atan2(y, x); }},
    {"hypotf", [](float x, float y) { return vtr::fmath::hypotf(x, y); },
     [](long double x, long double y) { return std::hypot(x, y); }},
};

} // namespace

TEST_CASE("fmath single: each function of one argument is within 1 ulp of the exact value") {
  for (const auto& f : single_errors::functions) {
    const auto found = single_errors::scan(f, 0, std::uint64_t{1} << 32, 40009);
    std::printf("  %s: %.4f ulp at 0x%08x\n", f.name, found.error, found.at);
    CHECK(found.error < 0.65);
  }
  // The square root is the nearest one.
  CHECK(single_errors::scan(single_errors::functions[0], 0, 0x7f800000, 10007).error <= 0.5);
}

TEST_CASE("fmath single: the functions of one argument take special values as C has them") {
  for (const auto& f : single_errors::functions)
    for (const float x : specials)
      for (const float signed_x : {x, -x}) {
        const double off = error(f.ours(signed_x), f.exact(signed_x));
        if (!(off < 1))
          std::printf("  %s(%a): %a\n", f.name, static_cast<double>(signed_x),
                      static_cast<double>(f.ours(signed_x)));
        CHECK(off < 1);
      }
  // The neighbours of where a result becomes infinite, 0 or a NaN.
  CHECK_EQ(vtr::fmath::expf(0x1.62e42ep6f), std::exp(0x1.62e42ep6f));
  CHECK_EQ(vtr::fmath::expf(0x1.62e430p6f), inf);
  CHECK_EQ(vtr::fmath::expf(-0x1.9fe368p6f), 0x1p-149f);
  CHECK_EQ(vtr::fmath::expf(-0x1.9fe36ap6f), 0.0f);
  CHECK(std::isnan(vtr::fmath::acosf(0x1.000002p0f)));
  CHECK(std::isnan(vtr::fmath::log1pf(-0x1.000002p0f)));
}

TEST_CASE("fmath single: the functions of two arguments are within 1 ulp of the exact value") {
  for (const auto& f : pair_functions) {
    random_bits bits{7};
    single_errors::worst found;
    const auto compare = [&](float a, float b) {
      const double off = error(f.ours(a, b), f.exact(a, b));
      if (off > found.error) {
        found.error = off;
        std::printf("  %s(%a, %a): %.4f ulp\n", f.name, static_cast<double>(a),
                    static_cast<double>(b), off);
      }
    };
    for (int i = 0; i < 100000; ++i) {
      compare(bits.any(), bits.any());
      compare(bits.near_one(1), bits.near_one(7)); // for powf, results that are finite
      compare(bits.near_one(12), bits.near_one(12));
      // A base next to 1 with a large exponent: the most digits of its logarithm.
      compare(1.0f + static_cast<float>(static_cast<int>(bits.next() % 4096) - 2048) * 0x1p-23f,
              bits.near_one(1) * 0x1p18f);
      compare(1.0f + static_cast<float>(static_cast<int>(bits.next() % 9) - 4) * 0x1p-23f,
              bits.near_one(1) * 0x1p28f);
    }
    CHECK(found.error < 0.65);
  }
  // A right triangle whose long side, 2^24 + 1, is in the middle between two floats.
  CHECK_EQ(vtr::fmath::hypotf(16777215.0f, 8192.0f), 16777216.0f);
}

TEST_CASE("fmath single: the functions of two arguments take special values as C has them") {
  for (const auto& f : pair_functions)
    for (const float a : specials)
      for (const float b : specials)
        for (int signs = 0; signs < 4; ++signs) {
          const float x = (signs & 1) != 0 ? -a : a, y = (signs & 2) != 0 ? -b : b;
          const double off = error(f.ours(x, y), f.exact(x, y));
          if (!(off < 1))
            std::printf("  %s(%a, %a): %a\n", f.name, static_cast<double>(x),
                        static_cast<double>(y), static_cast<double>(f.ours(x, y)));
          CHECK(off < 1);
        }
}

TEST_CASE("fmath single: angles next to a multiple of a quarter turn keep their digits") {
  // The float nearest to each multiple, and its neighbours: sinf or cosf is nearly 0 there.
  double worst = 0;
  for (int k = 1; k < 200000; ++k) {
    const auto nearest = static_cast<float>(k * 1.57079632679489661923132169163975144l);
    for (const float x : {nearest, std::nextafter(nearest, inf), std::nextafter(nearest, 0.0f)}) {
      const long double exact = x;
      worst = std::fmax(worst, error(vtr::fmath::sinf(x), std::sin(exact)));
      worst = std::fmax(worst, error(vtr::fmath::cosf(x), std::cos(exact)));
      worst = std::fmax(worst, error(vtr::fmath::tanf(x), std::tan(exact)));
    }
  }
  CHECK(worst < 0.65);
}

TEST_CASE("fmath single: the compiler calculates the bits that the program does") {
  constexpr std::size_t count = 40;
  using table = std::array<std::array<float, 15>, count>;
  constexpr auto fill = [](const std::array<float, count>& values) {
    namespace m = vtr::fmath;
    table results{};
    for (std::size_t i = 0; i < count; ++i) {
      const float x = values[i], y = values[count - 1 - i];
      results[i] = {m::sqrtf(x),     m::cbrtf(x), m::expf(x),    m::expm1f(x),    m::logf(x),
                    m::log1pf(x),    m::sinf(x),  m::cosf(x),    m::tanf(x),      m::asinf(1 / x),
                    m::acosf(1 / x), m::atanf(x), m::powf(x, y), m::atan2f(y, x), m::hypotf(x, y)};
    }
    return results;
  };
  constexpr auto values = [] {
    std::array<float, count> all{};
    float value = 1.0f / 7;
    for (float& each : all)
      each = value *= 1.37f;
    return all;
  }();
  constexpr table by_compiler = fill(values);
  std::array<float, count> read = values;
  asm volatile("" : : "r"(&read) : "memory");
  const table by_program = fill(read);
  for (std::size_t i = 0; i < count; ++i)
    for (std::size_t k = 0; k < 15; ++k)
      CHECK_EQ(std::bit_cast<std::uint32_t>(by_program[i][k]),
               std::bit_cast<std::uint32_t>(by_compiler[i][k]));
}
