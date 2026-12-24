// The two evaluations of vtr::fmath::sqrt give the same bits: the integer root, which
// constant evaluation takes, and the target's instruction, which run time takes where
// there is one. Each case reads its arguments through a volatile, so the compiler cannot
// evaluate the run-time side itself.
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vtr/fmath/sqrt.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace fmath = vtr::fmath;

constexpr std::uint64_t to_bits(double x) { return std::bit_cast<std::uint64_t>(x); }
constexpr double from_bits(std::uint64_t b) { return std::bit_cast<double>(b); }

constexpr std::uint64_t mix(std::uint64_t z) {
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}

// The arguments, by index, as bits. Those a wrong rounding fails on first: the doubles
// next to the square of a point halfway between two doubles, at an even and an odd
// exponent; then exact squares and their neighbours, subnormals, and any positive bits.
constexpr std::uint64_t argument(std::uint64_t i) {
  const std::uint64_t r = mix((i + 1) * 0x9e3779b97f4a7c15ull);
  const std::uint64_t exponent = 1 + (r >> 53) % 2046;
  const std::uint64_t neighbour = (r & 3) % 3; // 0, 1 or 2: below, at, above
  switch (i % 6) {
  case 0:
  case 1: {
    // (q + 1/2)^2 for q in [2^52, 2^53), its top 53 bits.
    const vtr::wide::UInt<128> half((((r >> 11) | (1ull << 52)) << 1) | 1);
    const vtr::wide::UInt<128> square = half * half;
    const bool wide = (square >> 107).low64() != 0;
    const std::uint64_t m = (square >> (wide ? 55u : 54u)).low64() + neighbour - 1;
    // half^2 is in [2^106, 2^108): the exponent's parity goes with the width.
    const std::uint64_t e = 2 * (1 + exponent % 1021) + (wide ? 0 : 1);
    return (e << 52) + (m & ((1ull << 52) - 1));
  }
  case 2: {
    const double root = static_cast<double>(1 + (r >> 38));
    return to_bits(root * root) + neighbour - 1;
  }
  case 3:
    return 1 + (r >> (12 + i % 52)); // subnormal, of every width
  case 4:
    return (exponent << 52) | (r % 5); // powers of two and what follows them
  default:
    return (exponent << 52) | (r >> 12);
  }
}

template <std::size_t First>
constexpr std::array<std::uint64_t, 60> constant_roots = [] {
  std::array<std::uint64_t, 60> out{};
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = to_bits(fmath::sqrt(from_bits(argument(First + i))));
  return out;
}();

double at_run_time(std::uint64_t b) {
  volatile std::uint64_t hidden = b;
  return fmath::sqrt(from_bits(hidden));
}

bool same(std::uint64_t x, std::uint64_t got, std::uint64_t want) {
  if (got != want)
    std::printf("  sqrt of %016llx: got %016llx want %016llx\n", static_cast<unsigned long long>(x),
                static_cast<unsigned long long>(got), static_cast<unsigned long long>(want));
  return got == want;
}

template <std::size_t... Block>
void compare_blocks(std::index_sequence<Block...>) {
  const auto one = [](std::size_t first, const std::array<std::uint64_t, 60>& roots) {
    for (std::size_t i = 0; i < roots.size(); ++i) {
      const std::uint64_t x = argument(first + i);
      REQUIRE(same(x, to_bits(at_run_time(x)), roots[i]));
    }
  };
  (one(Block * 60, constant_roots<Block * 60>), ...);
}

// Every class whose result is not a rounded root, with the bits that both evaluations give.
struct special {
  std::uint64_t x, root;
};
constexpr std::uint64_t sign = 1ull << 63;
constexpr std::array specials{
    special{0, 0},
    special{sign, sign},
    special{to_bits(fmath::inf), to_bits(fmath::inf)},
    special{to_bits(-fmath::inf), to_bits(fmath::nan)},
    special{to_bits(-1.0), to_bits(fmath::nan)},
    special{sign | 1, to_bits(fmath::nan)}, // the smallest negative subnormal
    special{0x7ff8000000000000, 0x7ff8000000000000},
    special{0xfff8000000000123, 0xfff8000000000123}, // a sign and a payload
    special{0x7ff0000000000001, 0x7ff0000000000001}, // signaling
    special{1, to_bits(0x1p-537)},
    special{0x7fefffffffffffff, 0x5fefffffffffffff}, // the largest double
};
constexpr bool specials_hold_in_constant_evaluation() {
  for (const special& s : specials)
    if (to_bits(fmath::sqrt(from_bits(s.x))) != s.root)
      return false;
  return true;
}
constexpr bool constant_specials_hold = specials_hold_in_constant_evaluation();

} // namespace

TEST_CASE("fmath sqrt: run time gives the bits of constant evaluation, hard arguments") {
  compare_blocks(std::make_index_sequence<10>{});
}

TEST_CASE("fmath sqrt: zeros, infinities, NaNs and negatives give fixed bits, both ways") {
  CHECK(constant_specials_hold);
  for (const special& s : specials)
    REQUIRE(same(s.x, to_bits(at_run_time(s.x)), s.root));
}

TEST_CASE("fmath sqrt: the integer root and the instruction agree on 600,000 arguments") {
  for (std::uint64_t i = 0; i < 600'000; ++i) {
    const std::uint64_t x = argument(i);
    const std::uint64_t root = to_bits(fmath::detail::sqrt_integer(from_bits(x)));
    REQUIRE(same(x, to_bits(at_run_time(x)), root));
    REQUIRE(same(x, to_bits(std::sqrt(from_bits(x))), root)); // the host's, for the reference
  }
}

TEST_CASE("fmath sqrt: a hosted 64-bit target takes the instruction") {
#if defined(__x86_64__) || (defined(__aarch64__) && defined(__clang__))
  CHECK(fmath::detail::sqrt_is_instruction);
#endif
}
