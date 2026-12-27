#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <random>
#include <type_traits>
#include <utility>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/hardware.hpp>
#include <vtr/random/predictable.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
// The reference key 00 01 .. 0f and messages 00 01 .. n-1 (SipHash paper, appendix A).
constexpr random::key ref_key{0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
std::uint64_t ref(std::size_t n) {
  std::byte m[64];
  for (std::size_t i = 0; i < n; ++i)
    m[i] = static_cast<std::byte>(i);
  return random::siphash24(ref_key, std::span<const std::byte>(m, n));
}

// A source that fails, and one that is stuck: the contract must reject the latter.
struct stuck_source {
  bool fill(std::span<std::byte> out) noexcept {
    std::memset(out.data(), 0xff, out.size());
    return true;
  }
};
} // namespace

TEST_CASE("random: siphash-2-4 reference vectors") {
  CHECK_EQ(ref(0), 0x726fdb47dd0e0e31ull);
  CHECK_EQ(ref(1), 0x74f839c593dc67fdull);
  CHECK_EQ(ref(7), 0xab0200f58b01d137ull);
  CHECK_EQ(ref(8), 0x93f5f5799a932462ull);
  CHECK_EQ(ref(15), 0xa129ca6149be45e5ull);
  CHECK_EQ(ref(63), 0x958a324ceb064572ull);
  static_assert(random::siphash24(ref_key, {}) == 0x726fdb47dd0e0e31ull);
}

// SipHash-1-3 over the same key and messages. The empty message's bytes (dc c4 0f 05 58 01
// ac ab) are the first of Rust's SipHasher13 test vectors; the rest are from an independent
// implementation of the paper's algorithm with c = 1, d = 3.
TEST_CASE("random: siphash-1-3 reference vectors") {
  const auto ref13 = [](std::size_t n) {
    std::byte m[64];
    for (std::size_t i = 0; i < n; ++i)
      m[i] = static_cast<std::byte>(i);
    return random::siphash13(ref_key, std::span<const std::byte>(m, n));
  };
  CHECK_EQ(ref13(0), 0xabac0158050fc4dcull);
  CHECK_EQ(ref13(1), 0xc9f49bf37d57ca93ull);
  CHECK_EQ(ref13(7), 0xd3927d989bb11140ull);
  CHECK_EQ(ref13(8), 0x369095118d299a8eull);
  CHECK_EQ(ref13(15), 0xd320d86d2a519956ull);
  CHECK_EQ(ref13(63), 0x9d199062b7bbb3a8ull);
  constexpr std::uint64_t at_compile_time = random::siphash13(ref_key, {});
  CHECK_EQ(at_compile_time, 0xabac0158050fc4dcull);
  const std::uint64_t w[2] = {0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
  CHECK_EQ(random::siphash13_words(ref_key, w), 0xcc4fdd1a7d908b66ull); // ref13(16)
}

TEST_CASE("random: siphash words form equals byte form") {
  const std::uint64_t w[2] = {0x0706050403020100ull, 0x0f0e0d0c0b0a0908ull};
  std::byte m[16];
  for (int i = 0; i < 16; ++i)
    m[i] = static_cast<std::byte>(i);
  CHECK_EQ(random::siphash24_words(ref_key, w), random::siphash24(ref_key, m));
  const random::key a = random::derive(ref_key, 1), b = random::derive(ref_key, 2);
  CHECK(!(a == b));
  CHECK(!(a == ref_key));
}

TEST_CASE("random: seeded source passes the entropy contract and is deterministic") {
  random::seeded_source s(42);
  CHECK(random::testing::entropy_contract(s) == nullptr);
  random::seeded_source x(7), y(7), z(8);
  std::byte a[32], b[32], c[32];
  CHECK(x.fill(a) && y.fill(b) && z.fill(c));
  CHECK(std::memcmp(a, b, 32) == 0);
  CHECK(std::memcmp(a, c, 32) != 0);
}

TEST_CASE("random: the contract rejects a stuck source") {
  stuck_source s;
  CHECK(random::testing::entropy_contract(s) != nullptr);
}

TEST_CASE("random: entropy_ref forwards") {
  random::seeded_source s(1);
  random::entropy_ref r(s);
  CHECK(random::testing::entropy_contract(r) == nullptr);
}

TEST_CASE("random: predictable_on_purpose gives its source's bytes and its answer") {
  random::seeded_source s(7), same(7);
  random::predictable_on_purpose chance(s);
  std::byte a[40], b[40];
  CHECK(chance.fill(a) && same.fill(b));
  CHECK(std::memcmp(a, b, 40) == 0);
  struct {
    bool fill(std::span<std::byte>) { return false; }
  } none;
  CHECK(!random::predictable_on_purpose(none).fill(a));
}

TEST_CASE("random: an entropy_ref of an entropy_ref refers to the source itself") {
  random::seeded_source s(7), same(7);
  random::entropy_ref once(s);
  const random::entropy_ref twice(once);
  random::seeded_source other(8);
  once = random::entropy_ref(other); // `twice` still means `s`
  std::byte a[40], b[40];
  CHECK(twice.fill(a) && same.fill(b));
  CHECK(std::memcmp(a, b, 40) == 0);
}

namespace {
// Scripted CPU instructions: `seed_fail`/`rand_fail` attempts fail before each success;
// values come from a seeded stream unless `stuck` forces one.
struct fake_hw {
  bool seed_ok = true, rand_ok = true;
  int seed_fail = 0, rand_fail = 0;
  int seed_left = 0, rand_left = 0;
  bool seed_dead = false;
  std::uint64_t stuck = 0;
  bool use_stuck = false;
  std::uint64_t counter = 1;
  int pauses = 0;
  bool has_seed() const noexcept { return seed_ok; }
  bool has_rand() const noexcept { return rand_ok; }
  std::uint64_t value() noexcept {
    const std::uint64_t w[1] = {counter++};
    return use_stuck ? stuck : random::siphash24_words(random::key{5, 6}, w);
  }
  bool seed(std::uint64_t& v) noexcept {
    if (seed_dead)
      return false;
    if (seed_left++ < seed_fail)
      return false;
    seed_left = 0;
    v = value();
    return true;
  }
  bool rand(std::uint64_t& v) noexcept {
    if (rand_left++ < rand_fail)
      return false;
    rand_left = 0;
    v = value();
    return true;
  }
  void pause() noexcept { ++pauses; }
};
} // namespace

TEST_CASE("random: hardware source prefers the seed instruction and retries") {
  fake_hw hw;
  hw.seed_fail = 3;
  random::hardware_source<fake_hw> s(hw);
  CHECK(random::testing::entropy_contract(s) == nullptr);
  CHECK(s.stats().seed_words > 0);
  CHECK_EQ(s.stats().rand_words, 0u);
  CHECK(s.stats().retries >= 3 * s.stats().seed_words);
  CHECK(s.hardware().pauses > 0);
}

TEST_CASE("random: hardware source falls back to the DRBG instruction") {
  fake_hw hw;
  hw.seed_ok = false;
  random::hardware_source<fake_hw> a(hw);
  CHECK(random::testing::entropy_contract(a) == nullptr);
  CHECK_EQ(a.stats().seed_words, 0u);
  CHECK(a.stats().rand_words > 0);
  // RDSEED present but exhausted: 128 attempts, then RDRAND.
  fake_hw dead;
  dead.seed_dead = true;
  random::hardware_source<fake_hw> b(dead);
  std::byte x[8];
  CHECK(b.fill(x));
  CHECK_EQ(b.stats().retries, 128u);
  CHECK_EQ(b.stats().rand_words, 1u);
}

TEST_CASE("random: hardware source fails closed") {
  fake_hw none;
  none.seed_ok = none.rand_ok = false;
  random::hardware_source<fake_hw> a(none);
  std::byte x[8];
  CHECK(!a.fill(x));
  // RDRAND failing 10 times in a row with no RDSEED.
  fake_hw broken;
  broken.seed_ok = false;
  broken.rand_fail = 10;
  random::hardware_source<fake_hw> b(broken);
  CHECK(!b.fill(x));
  // Stuck at all ones (the failure mode of some parts that still set CF), all zeros, or one
  // repeating value: health checks reject it.
  for (std::uint64_t v : {~std::uint64_t{0}, std::uint64_t{0}, std::uint64_t{0x1234}}) {
    fake_hw stuck;
    stuck.use_stuck = true;
    stuck.stuck = v;
    random::hardware_source<fake_hw> c(stuck);
    std::byte y[16];
    CHECK(!c.fill(y));
    CHECK(c.stats().health_failures > 0);
  }
}

TEST_CASE("random: generator bounds and uniformity") {
  random::generator g(random::key{1, 2});
  unsigned counts[10]{};
  for (int i = 0; i < 100000; ++i) {
    const auto v = g.below(10);
    REQUIRE(v < 10);
    ++counts[v];
  }
  for (unsigned c : counts) // mean 10000, sd ~95
    CHECK(c > 9500 && c < 10500);
  for (int i = 0; i < 1000; ++i) {
    const auto v = g.between(-1000, 1000);
    CHECK(v >= -1000 && v <= 1000);
  }
  CHECK_EQ(g.below(0), 0u);
  CHECK_EQ(g.between(5, 5), 5);
}

TEST_CASE("random: between is even over ranges of 2^32 values and more") {
  random::generator g(random::key{1, 2});
  // Three quarters of 2^64, wider than an int64_t; a remainder gives its lowest third half
  // of the draws. And 1.5 * 2^32 values, the same shape just past what below() takes.
  for (const std::int64_t third : {std::int64_t{0x4000000000000000}, std::int64_t{0x80000000}}) {
    const std::int64_t lo = -third - third / 2;
    const std::int64_t hi = -(lo + 1);
    unsigned counts[3]{};
    for (int i = 0; i < 90000; ++i) {
      const std::int64_t v = g.between(lo, hi);
      REQUIRE(v >= lo && v <= hi);
      ++counts[v < lo + third ? 0 : v < lo + third + third ? 1 : 2];
    }
    for (unsigned c : counts) // mean 30000, sd ~141
      CHECK(c > 29300 && c < 30700);
  }
}

TEST_CASE("random: between takes every range up to that of all int64_t") {
  constexpr std::int64_t least = std::numeric_limits<std::int64_t>::min();
  constexpr std::int64_t most = std::numeric_limits<std::int64_t>::max();
  random::generator g(random::key{5, 6});
  int negative = 0;
  for (int i = 0; i < 10000; ++i)
    negative += g.between(least, most) < 0;
  CHECK(negative > 4700 && negative < 5300); // mean 5000, sd 50
  int drawn = 0;
  for (int i = 0; i < 1000; ++i) {
    CHECK(g.between(most - 1, most) >= most - 1);
    CHECK(g.between(least, least + 1) <= least + 1);
    CHECK(g.between(least, -1) < 0);
    CHECK(g.between(-1, most) >= -1);
    // The last range that below() takes, and the first that it does not.
    const std::int64_t last = g.between(7, 7 + 0xfffffffeLL),
                       first = g.between(7, 7 + 0xffffffffLL);
    CHECK(last >= 7 && last <= 7 + 0xfffffffeLL);
    CHECK(first >= 7 && first <= 7 + 0xffffffffLL);
    drawn += first != 7;
  }
  CHECK(drawn > 990);           // all 2^32 values, and not below(0)'s one
  CHECK_EQ(g.between(6, 1), 6); // upside down: its first end
}

TEST_CASE("random: between draws the same small numbers as below") {
  random::generator a(random::key{7, 8}), b(random::key{7, 8});
  for (int i = 0; i < 1000; ++i)
    CHECK_EQ(a.between(-3, 6), std::int64_t{b.below(10)} - 3);
}

TEST_CASE("random: between gives the type of its ends, and the same numbers in each") {
  random::generator wide(random::key{7, 8});
  random::generator a = wide.copy(), b = wide.copy(), c = wide.copy();
  static_assert(std::is_same_v<decltype(a.between(1, 6)), int>);
  static_assert(std::is_same_v<decltype(a.between(1u, 6u)), unsigned>);
  static_assert(std::is_same_v<decltype(a.between(std::int64_t{1}, 6)), std::int64_t>);
  for (int i = 0; i < 1000; ++i) {
    const std::int64_t expected = wide.between(std::int64_t{-128}, std::int64_t{127});
    CHECK_EQ(std::int64_t{a.between(-128, 127)}, expected);
    CHECK_EQ(std::int64_t{b.between(std::int8_t{-128}, std::int8_t{127})}, expected);
    // An unsigned int past an int's largest value is no negative number.
    CHECK_EQ(std::int64_t{c.between(0x7fffff80u, 0x8000007fu)}, 0x80000000 + expected);
  }
}

TEST_CASE("random: between and below take unsigned numbers of 64 bits") {
  constexpr std::uint64_t half = std::uint64_t{1} << 63;
  constexpr std::uint64_t most = ~std::uint64_t{0};
  random::generator g(random::key{9, 10});
  int upper = 0;
  for (int i = 0; i < 10000; ++i) {
    upper += g.between(std::uint64_t{0}, most) >= half;
    CHECK(g.between(half, most) >= half);
    const std::uint64_t middle = g.between(half - 1, half);
    CHECK(middle == half - 1 || middle == half);
  }
  CHECK(upper > 4700 && upper < 5300); // mean 5000, sd 50
  // A small bound of 64 bits draws what one of 32 bits does, and a large one is not cut.
  random::generator wide = g.copy();
  int past = 0;
  for (int i = 0; i < 1000; ++i) {
    CHECK_EQ(wide.below(std::uint64_t{52}), std::uint64_t{g.below(52)});
    const std::uint64_t drawn = wide.copy().below(std::uint64_t{1} << 33);
    CHECK(drawn < std::uint64_t{1} << 33);
    past += drawn > 0xffffffffu;
  }
  CHECK(past > 400 && past < 600);
  CHECK_EQ(g.below(std::uint64_t{0}), std::uint64_t{0});
  CHECK_EQ(g.below(std::uint64_t{1}), std::uint64_t{0});
}

namespace {
template <class T>
concept between_takes = requires(random::generator& g, T end) { g.between(end, end); };
} // namespace

TEST_CASE("random: between refuses a fraction") {
  CHECK(between_takes<int>);
  CHECK(!between_takes<double>);
  CHECK(!between_takes<float>);
}

TEST_CASE("random: a generator is not copied unasked, and copy() repeats its numbers") {
  CHECK(!std::is_copy_constructible_v<random::generator>);
  CHECK(!std::is_copy_assignable_v<random::generator>);
  static_assert(std::is_nothrow_move_constructible_v<random::generator>);
  static_assert(std::is_nothrow_move_assignable_v<random::generator>);
  random::generator ada(random::key{1, 2});
  (void)ada.next(); // not only from the start
  random::generator again = ada.copy();
  random::generator taken = ada.copy();
  random::generator moved = std::move(taken); // NOLINT(performance-move-const-arg): no copy
  random::generator fresh(random::key{1, 2});
  CHECK(again.copy().next() != fresh.next());
  for (int i = 0; i < 100; ++i) {
    const std::uint64_t number = ada.next();
    CHECK_EQ(again.next(), number);
    CHECK_EQ(moved.next(), number);
  }
}

TEST_CASE("random: the standard's algorithms and distributions take a generator") {
  static_assert(std::uniform_random_bit_generator<random::generator>);
  static_assert((random::generator::min)() == 0);
  static_assert((random::generator::max)() == ~std::uint64_t{0});
  random::generator luck(random::key{3, 4});
  random::generator same = luck.copy();
  CHECK_EQ(luck(), same.next());
  std::array<int, 6> first_place{};
  for (int i = 0; i < 6000; ++i) {
    std::array<int, 6> cards{0, 1, 2, 3, 4, 5};
    std::ranges::shuffle(cards, luck);
    ++first_place[static_cast<std::size_t>(cards[0])];
    std::ranges::sort(cards);
    CHECK((cards == std::array<int, 6>{0, 1, 2, 3, 4, 5}));
  }
  for (const int times : first_place) // mean 1000, sd 29
    CHECK(times > 850 && times < 1150);
}

TEST_CASE("random: make_key gives a key, or throws when the source has nothing to give") {
  random::seeded_source chance(7), same(7);
  random::key filled{0, 0};
  REQUIRE(random::make_key(same, filled));
  CHECK(random::make_key(chance) == filled);
  CHECK(random::make_key(random::seeded_source(7)) == filled); // from one made on the spot
  random::entropy_ref any(same);
  CHECK(!(random::make_key(any) == filled)); // the next sixteen bytes
  struct {
    bool fill(std::span<std::byte>) { return false; }
  } broken;
  bool caught = false;
  try {
    (void)random::make_key(broken);
  } catch (const io_failure& failure) {
    caught = failure.code() == errc::io_failure;
  }
  CHECK(caught);
}

TEST_CASE("random: a generator made from a source has the source's secret, and none is made "
          "from one with nothing to give") {
  random::seeded_source chance(7), same(7);
  random::generator luck = random::generator::from(chance);
  random::generator expected(random::make_key(same));
  random::generator on_the_spot = random::generator::from(random::seeded_source(7));
  random::entropy_ref any(same);
  random::generator other = random::generator::from(any); // the next sixteen bytes
  for (int i = 0; i < 10; ++i) {
    const std::uint64_t number = expected.next();
    CHECK_EQ(luck.next(), number);
    CHECK_EQ(on_the_spot.next(), number);
    CHECK(other.next() != number);
  }
  // It has written half a key when it fails.
  struct {
    bool fill(std::span<std::byte> out) {
      out[0] = std::byte{1};
      return false;
    }
  } broken;
  bool caught = false;
  try {
    (void)random::generator::from(broken);
  } catch (const io_failure& failure) {
    caught = failure.code() == errc::io_failure;
  }
  CHECK(caught);
}

TEST_CASE("random: generator rekeys and stays deterministic per key") {
  random::generator a(random::key{3, 4}), b(random::key{3, 4});
  std::uint64_t last = 0;
  for (std::uint64_t i = 0; i < random::generator::rekey_interval + 10; ++i) {
    last = a.next();
    CHECK_EQ(last, b.next());
  }
  random::generator c = a.fork();
  CHECK(c.next() != a.next());
  random::seeded_source s(9);
  random::generator d(random::key{0, 0});
  CHECK(random::seed_from(s, d));
  CHECK(d.next() != random::generator(random::key{0, 0}).next());
}
