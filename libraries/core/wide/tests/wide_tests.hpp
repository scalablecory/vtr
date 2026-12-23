// The wide test suite. Included by wide_test.cpp (the target's native limb) and
// wide32_test.cpp (VTR_WIDE_LIMB_BITS=32), so both limb sizes pass the same cases.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vtr/testing/testing.hpp>
#include <vtr/wide/wide.hpp>

#ifndef WIDE_SUITE
#error "define WIDE_SUITE (the test-name prefix) before including"
#endif

namespace {
using namespace vtr::wide;
__extension__ using u128 = unsigned __int128;
__extension__ using i128 = __int128;

// splitmix64: a fixed-seed stream for the randomized cases.
struct rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  // Words that stress carries and quotient correction: zero, all ones, top bit, small,
  // and random, mixed.
  std::uint64_t edgy() noexcept {
    switch (next() % 8) {
    case 0:
      return 0;
    case 1:
      return ~0ull;
    case 2:
      return 0x8000000000000000ull;
    case 3:
      return 1;
    case 4:
      return ~0ull << (next() % 64);
    case 5:
      return 0xffffffff00000000ull | (next() & 0xffffffffu);
    default:
      return next();
    }
  }
};

u128 to_u128(const UInt<128>& v) {
  return static_cast<u128>(v.low64()) | (static_cast<u128>((v >> 64).low64()) << 64);
}
UInt<128> from_u128(u128 v) {
  return (UInt<128>(static_cast<std::uint64_t>(v >> 64)) << 64) |
         UInt<128>(static_cast<std::uint64_t>(v));
}

// What the compiler makes of __int128. On Windows it calls its runtime library for these
// three, which that system does not have, so they are written out there.
#ifdef _WIN32
u128 quotient(u128 a, u128 b) {
  u128 q = 0, r = 0;
  for (int i = 127; i >= 0; --i) {
    const bool over = (r >> 127) != 0; // the shift below drops this bit, so r exceeds b
    r = (r << 1) | ((a >> i) & 1);
    if (over || r >= b) {
      r -= b;
      q |= static_cast<u128>(1) << i;
    }
  }
  return q;
}
i128 quotient(i128 a, i128 b) {
  const auto size = [](i128 v) { return v < 0 ? -static_cast<u128>(v) : static_cast<u128>(v); };
  const u128 q = quotient(size(a), size(b));
  return static_cast<i128>((a < 0) != (b < 0) ? -q : q);
}
double nearest(u128 v) {
  int shift = 0;
  bool dropped = false; // kept in the last bit, below what a double rounds at
  for (; (v >> 64) != 0; ++shift) {
    dropped |= (v & 1) != 0;
    v >>= 1;
  }
  return std::ldexp(static_cast<double>(static_cast<std::uint64_t>(v) | (dropped ? 1 : 0)), shift);
}
#else
u128 quotient(u128 a, u128 b) { return a / b; }
i128 quotient(i128 a, i128 b) { return a / b; }
double nearest(u128 v) { return static_cast<double>(v); }
#endif

template <std::size_t B>
UInt<B> random_wide(rng& r, bool edgy) {
  UInt<B> v;
  for (std::size_t i = 0; i < B / 64; ++i)
    v |= UInt<B>(edgy ? r.edgy() : r.next()) << (64 * i);
  // A random length, so divisors and dividends of every limb count occur.
  return v >> (r.next() % B);
}

// The slow reference: one bit at a time.
template <std::size_t B>
void bit_divmod(const UInt<B>& u, const UInt<B>& v, UInt<B>& q, UInt<B>& r) {
  q = {};
  r = {};
  for (std::size_t i = B; i-- > 0;) {
    r = (r << 1) | UInt<B>(u.bit(i) ? 1u : 0u);
    if (r >= v) {
      r -= v;
      q |= UInt<B>(1u) << i;
    }
  }
}

template <std::size_t B>
void check_division(rng& r, int rounds) {
  for (int i = 0; i < rounds; ++i) {
    const UInt<B> u = random_wide<B>(r, true);
    UInt<B> v = random_wide<B>(r, true);
    if (v.is_zero())
      v = UInt<B>(1u);
    UInt<B> q, rem, q2, rem2;
    divmod(u, v, q, rem);
    bit_divmod(u, v, q2, rem2);
    REQUIRE(q == q2);
    REQUIRE(rem == rem2);
  }
}
} // namespace

TEST_CASE(WIDE_SUITE ": limb size is what was asked for") {
#if defined(VTR_WIDE_LIMB_BITS) && VTR_WIDE_LIMB_BITS == 32
  CHECK_EQ(limb_bits, 32u);
#else
  CHECK_EQ(limb_bits, 64u);
#endif
  CHECK_EQ(sizeof(UInt<256>), 32u);
  CHECK_EQ(sizeof(Int<128>), 16u);
}

TEST_CASE(WIDE_SUITE ": 128-bit add, sub, mul, div, mod and shifts match __int128") {
  rng r{1};
  for (int i = 0; i < 20000; ++i) {
    const u128 a = (static_cast<u128>(r.edgy()) << 64) | r.edgy();
    u128 b = ((static_cast<u128>(r.edgy()) << 64) | r.edgy()) >> (r.next() % 128);
    if (b == 0)
      b = 3;
    const UInt<128> wa = from_u128(a), wb = from_u128(b);
    REQUIRE(to_u128(wa + wb) == a + b);
    REQUIRE(to_u128(wa - wb) == a - b);
    REQUIRE(to_u128(wa * wb) == a * b);
    const u128 q = quotient(a, b);
    REQUIRE(to_u128(wa / wb) == q);
    REQUIRE(to_u128(wa % wb) == a - q * b);
    const unsigned s = static_cast<unsigned>(r.next() % 128);
    REQUIRE(to_u128(wa << s) == a << s);
    REQUIRE(to_u128(wa >> s) == a >> s);
    REQUIRE((wa < wb) == (a < b));
    UInt<128> sum;
    REQUIRE(add_overflow(wa, wb, sum) == (a + b < a));
    REQUIRE(sub_overflow(wa, wb, sum) == (b > a));
  }
}

TEST_CASE(WIDE_SUITE ": signed 128-bit ops match __int128") {
  rng r{2};
  for (int i = 0; i < 20000; ++i) {
    const i128 a = static_cast<i128>((static_cast<u128>(r.edgy()) << 64) | r.edgy());
    i128 b = static_cast<i128>((static_cast<u128>(r.edgy()) << 64) | r.edgy()) >> (r.next() % 127);
    if (b == 0 || (b == -1 && a == static_cast<i128>(static_cast<u128>(1) << 127)))
      b = 7;
    const Int<128> wa(from_u128(static_cast<u128>(a))), wb(from_u128(static_cast<u128>(b)));
    const i128 q = quotient(a, b);
    REQUIRE(static_cast<i128>(to_u128((wa / wb).u)) == q);
    REQUIRE(static_cast<i128>(to_u128((wa % wb).u)) == a - q * b);
    REQUIRE(static_cast<i128>(to_u128((wa * wb).u)) ==
            static_cast<i128>(static_cast<u128>(a) * static_cast<u128>(b)));
    REQUIRE((wa < wb) == (a < b));
    const unsigned s = static_cast<unsigned>(r.next() % 128);
    REQUIRE(static_cast<i128>(to_u128((wa >> s).u)) == (a >> s));
    Int<128> out;
    i128 expect;
    REQUIRE(add_overflow(wa, wb, out) == __builtin_add_overflow(a, b, &expect));
    REQUIRE(sub_overflow(wa, wb, out) == __builtin_sub_overflow(a, b, &expect));
    REQUIRE(mul_overflow(wa, wb, out) == __builtin_mul_overflow(a, b, &expect));
  }
}

TEST_CASE(WIDE_SUITE ": division of 192 to 1024 bits matches bit-by-bit division") {
  rng r{3};
  check_division<192>(r, 3000);
  check_division<256>(r, 3000);
  check_division<512>(r, 1000);
  check_division<1024>(r, 200);
}

TEST_CASE(WIDE_SUITE ": Knuth D add-back and two-step correction cases") {
  // Divisor top limbs that make the first quotient estimate two too large, and dividends
  // that force the rare add-back (the classic 0x8000.../0x7fff... patterns).
  const auto u = UInt<256>::from_decimal(
      "57896044618658097711785492504343953926634992332820282019728792003956564819968"); // 2^255
  const auto v = (UInt<256>(1u) << 191) - UInt<256>(1u);
  UInt<256> q, rem, q2, rem2;
  divmod(u, v, q, rem);
  bit_divmod(u, v, q2, rem2);
  CHECK(q == q2);
  CHECK(rem == rem2);
  // 0x7fff_ffff_8000_0000_0000_0000_0000_0000 / 0x8000_0000_0000_0001 style (Hacker's
  // Delight test vectors, scaled to limbs).
  const UInt<256> d = (UInt<256>(0x8000000000000000ull) << 64) | UInt<256>(1u);
  const UInt<256> n = (UInt<256>(0x7fffffffffffffffull) << 128) | (UInt<256>(~0ull) << 64);
  divmod(n, d, q, rem);
  bit_divmod(n, d, q2, rem2);
  CHECK(q == q2);
  CHECK(rem == rem2);
  CHECK(q * d + rem == n);
  // u = q v - 1 with v = 2^191 + 2^64 - 1: the estimate from the top two divisor limbs
  // (2^63, 0) is q, one too large because of the all-ones low limb, so the subtraction
  // borrows and the add-back runs (random operands with 64-bit limbs never reach it;
  // gcov showed it).
  const UInt<256> v3 = (UInt<256>(0x8000000000000000ull) << 128) | UInt<256>(~0ull);
  const UInt<256> qq(0x8000000000003039ull);
  const UInt<256> u3 = qq * v3 - UInt<256>(1u);
  divmod(u3, v3, q, rem);
  CHECK(q == qq - UInt<256>(1u));
  CHECK(rem == v3 - UInt<256>(1u));
}

TEST_CASE(WIDE_SUITE ": multiplication is commutative and distributes over addition") {
  rng r{4};
  for (int i = 0; i < 2000; ++i) {
    const auto a = random_wide<384>(r, true), b = random_wide<384>(r, true),
               c = random_wide<384>(r, true);
    REQUIRE(a * b == b * a);
    REQUIRE(a * (b + c) == a * b + a * c);
    // The full product's low half is the truncated product; its high half is the excess.
    const auto f = mul_full(a, b);
    REQUIRE(UInt<384>(f) == a * b);
    UInt<384> t;
    REQUIRE(mul_overflow(a, b, t) == !UInt<384>(f >> 384).is_zero());
  }
}

TEST_CASE(WIDE_SUITE ": isqrt is the floor square root") {
  rng r{5};
  for (int i = 0; i < 3000; ++i) {
    const auto n = random_wide<256>(r, i % 2 == 0);
    const auto s = isqrt(n);
    REQUIRE(mul_full(s, s) <= UInt<512>(n));
    const auto s1 = UInt<512>(s) + UInt<512>(1u);
    REQUIRE(s1 * s1 > UInt<512>(n));
  }
  CHECK(isqrt(UInt<128>(0u)) == UInt<128>(0u));
  CHECK(isqrt(UInt<128>(15u)) == UInt<128>(3u));
  CHECK(isqrt(UInt<128>(16u)) == UInt<128>(4u));
  CHECK(isqrt(UInt<128>::max()) == UInt<128>(~0ull));
  static_assert(isqrt(UInt<128>(1'000'000u)) == UInt<128>(1000u));
}

TEST_CASE(WIDE_SUITE ": to_double rounds to nearest even") {
  rng r{6};
  for (int i = 0; i < 20000; ++i) {
    const u128 a = ((static_cast<u128>(r.edgy()) << 64) | r.edgy()) >> (r.next() % 128);
    REQUIRE(from_u128(a).to_double() == nearest(a));
  }
  // Above 128 bits: 2^200 + 2^147 is a tie (rounds to even, down); one more ulp-bit
  // below breaks the tie upward.
  const auto base = UInt<256>(1u) << 200;
  CHECK((base + (UInt<256>(1u) << 147)).to_double() == 0x1p200);
  CHECK((base + (UInt<256>(1u) << 147) + UInt<256>(1u)).to_double() == 0x1p200 + 0x1p148);
  CHECK(Int<256>(-3).to_double() == -3.0);
  CHECK(UInt<1024>::max().to_double() > 1e307);
}

TEST_CASE(WIDE_SUITE ": decimal round trip and signed construction") {
  const char* digits =
      "115792089237316195423570985008687907853269984665640564039457584007913129639935";
  const auto v = UInt<256>::from_decimal(digits);
  CHECK(v == UInt<256>::max());
  char buf[100]{};
  char* end = to_chars(buf, buf + sizeof buf, v);
  REQUIRE(end != nullptr);
  CHECK(std::strncmp(buf, digits, static_cast<std::size_t>(end - buf)) == 0);
  CHECK_EQ(static_cast<std::size_t>(end - buf), std::strlen(digits));
  CHECK(to_chars(buf, buf + 5, v) == nullptr);
  const auto neg = Int<256>::from_decimal("-12345678901234567890123456789");
  end = to_chars(buf, buf + sizeof buf, neg);
  CHECK(std::strncmp(buf, "-12345678901234567890123456789", 30) == 0);
  CHECK(Int<128>(-1) == Int<128>(UInt<128>::max()));
  CHECK(Int<256>(Int<128>(-5)) == Int<256>(-5));
  CHECK(Int<128>(std::numeric_limits<std::int64_t>::min()).to_double() == -0x1p63);
  CHECK(Int<128>::min() < Int<128>(0));
  CHECK(Int<128>::min().magnitude() == UInt<128>(1u) << 127);
}

TEST_CASE(WIDE_SUITE ": everything is usable in constant expressions") {
  constexpr auto big = UInt<256>(1u) << 200;
  constexpr auto q = big / UInt<256>(3u);
  static_assert(q * UInt<256>(3u) + big % UInt<256>(3u) == big);
  static_assert(Int<128>(-7) / Int<128>(2) == Int<128>(-3));
  static_assert(Int<128>(-7) % Int<128>(2) == Int<128>(-1));
  static_assert((Int<128>(-7) >> 1) == Int<128>(-4));
  static_assert(square(Int<128>(-3)) == UInt<256>(9u));
  // The same at run time: constant evaluation and generated code agree.
  volatile unsigned shift = 200, three = 3;
  const auto rbig = UInt<256>(1u) << shift;
  CHECK(rbig == big);
  CHECK(rbig / UInt<256>(three) == q);
  CHECK(Int<128>(-7) / Int<128>(static_cast<int>(three) - 1) == Int<128>(-3));
}
