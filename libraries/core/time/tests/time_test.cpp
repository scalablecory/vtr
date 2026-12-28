#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/tick_scale.hpp>
#include <vtr/time/timer_heap.hpp>

#include "heap_model.hpp"

#include <algorithm>
#include <random>
#include <type_traits>
#include <vector>

using namespace vtr::time;

// The deadline and three links (decision 0093): 32 bytes on a 64-bit target, 16 before.
static_assert(sizeof(timer_node) == sizeof(instant) + 3 * sizeof(void*));
static_assert(sizeof(timer_heap) == sizeof(void*) + sizeof(std::size_t));
static_assert(sizeof(duration) == 8 && sizeof(instant) == 8);

namespace {
using vtr::testing::panics;
// Ends a panics() child right after the step that should have panicked.
[[noreturn]] void survived() { vtr::testing::exit_child(0); }
} // namespace

// duration and instant

TEST_CASE("time: unit constructors and counts") {
  static_assert(nanoseconds(7).ns == 7);
  static_assert(microseconds(3).ns == 3'000);
  static_assert(milliseconds(3).ns == 3'000'000);
  static_assert(seconds(3).ns == 3'000'000'000);
  CHECK_EQ(seconds(2).count_ms(), 2000);
  CHECK_EQ(milliseconds(5).count_us(), 5000);
  CHECK_EQ(microseconds(1999).count_ms(), 1); // truncates toward zero
  CHECK_EQ(nanoseconds(-1999).count_us(), -1);
  CHECK(duration::zero() == nanoseconds(0));
  CHECK(duration{} == duration::zero());
  CHECK_EQ(minutes(3).ns, 180'000'000'000);
  CHECK_EQ(hours(2).ns, 7'200'000'000'000);
  CHECK(minutes(200'000'000'000) == duration::max());
  CHECK(hours(-200'000'000'000) == duration::min());
}

TEST_CASE("time: a literal is a whole number of its unit") {
  using namespace vtr::literals;
  CHECK_EQ((7_ns).ns, 7);
  CHECK_EQ((7_us).ns, 7'000);
  CHECK_EQ((7_ms).ns, 7'000'000);
  CHECK_EQ((7_s).ns, 7'000'000'000);
  CHECK_EQ((7_min).ns, 420'000'000'000);
  CHECK_EQ((7_h).ns, 25'200'000'000'000);
  CHECK(0_s == duration::zero());
  CHECK(9'223'372'036'854'775'807_ns == duration::max());
}

namespace {
template <class V>
concept counts_nanoseconds = requires(V v) { nanoseconds(v); };
template <class V>
concept counts_microseconds = requires(V v) { microseconds(v); };
template <class V>
concept counts_milliseconds = requires(V v) { milliseconds(v); };
template <class V>
concept counts_seconds = requires(V v) { seconds(v); };
template <class V>
concept counts_minutes = requires(V v) { minutes(v); };
template <class V>
concept counts_hours = requires(V v) { hours(v); };
template <class V>
concept multiplies = requires(duration d, V v) { d * v; };
template <class V>
concept divides = requires(duration d, V v) { d / v; };

// One check for each call, so that a failure names the one it is about.
template <class V>
void refuses_a_fraction() {
  CHECK(!counts_nanoseconds<V>);
  CHECK(!counts_microseconds<V>);
  CHECK(!counts_milliseconds<V>);
  CHECK(!counts_seconds<V>);
  CHECK(!counts_minutes<V>);
  CHECK(!counts_hours<V>);
  CHECK(!multiplies<V>);
  CHECK(!divides<V>);
}
template <class V>
void takes_whole_numbers() {
  CHECK(counts_nanoseconds<V>);
  CHECK(counts_microseconds<V>);
  CHECK(counts_milliseconds<V>);
  CHECK(counts_seconds<V>);
  CHECK(counts_minutes<V>);
  CHECK(counts_hours<V>);
  CHECK(multiplies<V>);
  CHECK(divides<V>);
}
} // namespace

TEST_CASE("time: a floating value is no count of a duration, and does not scale one") {
  refuses_a_fraction<float>();
  refuses_a_fraction<double>();
  refuses_a_fraction<long double>();
}

TEST_CASE("time: a whole number of any type counts and scales a duration") {
  takes_whole_numbers<int>();
  takes_whole_numbers<unsigned>();
  takes_whole_numbers<std::uint8_t>();
  takes_whole_numbers<std::size_t>();
  takes_whole_numbers<std::int64_t>();
  CHECK_EQ(seconds(std::uint8_t{200}).count_ms(), 200'000);
  CHECK_EQ((seconds(1) * 3u / std::uint8_t{2}).count_ms(), 1500);
}

TEST_CASE("time: duration arithmetic and ordering") {
  duration d = milliseconds(10);
  CHECK(d + milliseconds(5) == milliseconds(15));
  CHECK(d - milliseconds(15) == milliseconds(-5)); // signed
  CHECK(d * 3 == milliseconds(30));
  CHECK(d / 4 == microseconds(2500));
  d += seconds(1);
  CHECK(d == milliseconds(1010));
  d -= milliseconds(10);
  CHECK(d == seconds(1));
  CHECK(milliseconds(1) < seconds(1));
  CHECK(milliseconds(-1) < duration::zero());
  CHECK(duration::max() > seconds(1'000'000'000));
}

// Each was signed overflow, undefined, and rejected in constant evaluation: only instant
// plus or minus a positive duration saturated, though the README said all of it did.
static_assert(duration::max() + milliseconds(1) == duration::max());
static_assert(duration::min() - nanoseconds(1) == duration::min());
static_assert(duration::max() * 2 == duration::max());
static_assert(duration::max() * -2 == duration::min());
static_assert(duration::min() / -1 == duration::max());
static_assert(seconds(10'000'000'000) == duration::max()); // about 317 years
static_assert(milliseconds(-10'000'000'000'000) == duration::min());
static_assert(microseconds(10'000'000'000'000'000) == duration::max());
static_assert(instant::min() + duration{-1} == instant::min());
static_assert(instant::max() - duration{-1} == instant::max());
static_assert(instant::max() - instant{-1} == duration::max());
static_assert(instant::min() - instant{1} == duration::min());

TEST_CASE("time: duration and instant arithmetic saturates in every direction") {
  // The same at run time (the operands unknown to the compiler).
  volatile std::int64_t big = std::numeric_limits<std::int64_t>::max();
  CHECK(duration{big} + duration{big} == duration::max());
  CHECK(seconds(big) == duration::max());
  CHECK(instant{-big} - instant{big} == duration::min());
  CHECK(instant{-big - 1} + duration{-big} == instant::min());
  CHECK((seconds(2) - seconds(3)).ns == -1'000'000'000); // in range: exact
}

TEST_CASE("time: instant plus a duration saturates at max, which means never") {
  instant t{100};
  CHECK((t + milliseconds(1)).ns == 1'000'100);
  CHECK((t + duration::max()) == instant::max());
  CHECK((instant::max() + nanoseconds(1)) == instant::max());
  CHECK((instant{instant::max().ns - 5} + nanoseconds(5)) == instant::max());
  CHECK((instant{instant::max().ns - 5} + nanoseconds(4)).ns == instant::max().ns - 1);
  instant u{100};
  u += duration::max();
  CHECK(u == instant::max());
  CHECK((t + nanoseconds(-40)) == instant{60}); // negative durations move back
}

TEST_CASE("time: instant differences, subtraction and the epoch") {
  CHECK((instant{5} - instant{2}) == nanoseconds(3));
  CHECK((instant{2} - instant{5}) == nanoseconds(-3));
  CHECK((instant{50} - milliseconds(0)) == instant{50});
  CHECK((instant{50} - nanoseconds(20)) == instant{30});
  CHECK(instant{42}.since_epoch() == nanoseconds(42));
  CHECK(instant{1} < instant::max());
}

TEST_CASE("time: instant::min() is below every instant, those before the epoch included") {
  const instant before_epoch = instant{50} - nanoseconds(100);
  CHECK(before_epoch.ns == -50);
  CHECK(instant::min() < before_epoch);
  CHECK(instant::min() < instant{});
  // Subtraction saturates at min() as addition does at max().
  CHECK((instant::min() - seconds(1)) == instant::min());
  CHECK((instant{-5} - duration::max()) == instant::min());
}

namespace {
struct counting_clock {
  std::int64_t t = 0;
  int reads = 0;
  instant now() noexcept {
    ++reads;
    return instant{t};
  }
};
struct not_a_clock {
  std::int64_t now() { return 0; }
};
// Right type, but a read that may throw: not a clock (decision 0096 item 15).
struct throwing_clock {
  instant now() { return {}; }
};
} // namespace

TEST_CASE("time: clock_ref reads the clock it refers to, once per call") {
  static_assert(vtr::time::clock<counting_clock>);
  static_assert(!vtr::time::clock<not_a_clock>);
  CHECK(!vtr::time::clock<throwing_clock>); // at run time, so a mutation of the concept is killed
  counting_clock c;
  clock_ref r(c);
  c.t = 7;
  CHECK(r.now() == instant{7});
  c.t = 9;
  clock_ref copy = r; // a copy refers to the same clock
  CHECK(copy.now() == instant{9});
  CHECK_EQ(c.reads, 2);
  static_assert(std::is_trivially_copyable_v<clock_ref>);
}

namespace {
struct fixed_clock { // one that is read without being changed
  instant now() const noexcept { return instant{3}; }
};
instant read(clock_ref clock) { return clock.now(); }
template <class C>
concept taken_as_a_clock = requires(C&& c) { read(static_cast<C &&>(c)); };
} // namespace
TEST_CASE("time: a function that takes a clock_ref takes the clock as it is, but no temporary") {
  counting_clock c;
  c.t = 5;
  CHECK(read(c) == instant{5});
  const fixed_clock fixed;
  CHECK(read(fixed) == instant{3});
  CHECK(read(clock_ref(c)) == instant{5}); // a clock_ref may be one: it is copied
  CHECK((taken_as_a_clock<counting_clock&> && taken_as_a_clock<const fixed_clock&>));
  CHECK((!taken_as_a_clock<counting_clock> && !taken_as_a_clock<fixed_clock>));
  CHECK(!taken_as_a_clock<const fixed_clock>);
  CHECK((!taken_as_a_clock<not_a_clock&> && !taken_as_a_clock<throwing_clock&>));
}

// timer_heap

namespace {
struct named_node : timer_node {
  int name = 0;
};
template <class N>
void stays_where_it_is() {
  CHECK(!std::is_copy_constructible_v<N>);
  CHECK(!std::is_move_constructible_v<N>);
  CHECK(!std::is_copy_assignable_v<N>);
  CHECK(!std::is_move_assignable_v<N>);
  CHECK(std::is_default_constructible_v<N>);
}
} // namespace

TEST_CASE("time: a node is neither copied nor moved, and nor is a type that derives from it") {
  stays_where_it_is<timer_node>();
  stays_where_it_is<named_node>();
}

TEST_CASE("time: an empty heap has no deadline and pops nothing") {
  timer_heap h;
  CHECK(h.empty());
  CHECK_EQ(h.size(), 0u);
  CHECK(h.next() == instant::max());
  CHECK(h.pop_expired(instant::max()) == nullptr);
}

TEST_CASE("time: insert arms a node; next is the earliest deadline") {
  timer_heap h;
  timer_node a, b, c;
  CHECK(!a.armed());
  a.when = instant{30};
  b.when = instant{10};
  c.when = instant{20};
  h.insert(a);
  CHECK(a.armed());
  CHECK(h.next() == instant{30});
  h.insert(b);
  CHECK(h.next() == instant{10});
  h.insert(c);
  CHECK(h.next() == instant{10});
  CHECK_EQ(h.size(), 3u);
}

TEST_CASE("time: a node that is left out of the count is in the heap all the same") {
  timer_heap h;
  timer_node a, b;
  a.when = instant{10};
  b.when = instant{20};
  h.insert(a);
  h.leave_out_one();
  CHECK_EQ(h.size(), 0u);
  CHECK(!h.empty());
  CHECK(h.next() == instant{10});
  h.insert(b);
  CHECK_EQ(h.size(), 1u);
  CHECK(h.pop_expired(instant{10}) == &a);
  h.count_one_again(); // it has gone, so the count is of the others
  CHECK_EQ(h.size(), 1u);
}

TEST_CASE("time: pop_expired returns only nodes due at now, earliest first") {
  timer_heap h;
  timer_node a, b;
  a.when = instant{10};
  b.when = instant{20};
  h.insert(b);
  h.insert(a);
  CHECK(h.pop_expired(instant{5}) == nullptr);
  CHECK(h.pop_expired(instant{9}) == nullptr);
  CHECK(h.pop_expired(instant{10}) == &a); // due exactly at its deadline
  CHECK(!a.armed());
  CHECK(h.pop_expired(instant{15}) == nullptr);
  CHECK(h.pop_expired(instant{20}) == &b);
  CHECK(h.empty());
}

TEST_CASE("time: insert never refuses: 100000 nodes arm, and pop in order with no recursion") {
  // The heap has no capacity (decision 0093). Inserted in descending order every node
  // becomes the new root, so the first pop merges a list of 99999 children: the
  // merge must be iterative to survive it.
  timer_heap h;
  std::vector<timer_node> nodes(100'000);
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    nodes[i].when = instant{static_cast<std::int64_t>(nodes.size() - i)};
    h.insert(nodes[i]);
  }
  CHECK_EQ(h.size(), nodes.size());
  std::int64_t expect = 1;
  bool ordered = true;
  while (auto* p = h.pop_expired(instant::max()))
    ordered = ordered && p->when.ns == expect++;
  CHECK(ordered);
  CHECK_EQ(expect, static_cast<std::int64_t>(nodes.size()) + 1);
  // Ascending: every node a child of the first, the same long list.
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    nodes[i].when = instant{static_cast<std::int64_t>(i)};
    h.insert(nodes[i]);
  }
  h.erase(nodes[0]); // erasing the root merges them too
  CHECK(h.next() == instant{1});
  for (std::size_t i = 1; i < nodes.size(); i += 2)
    h.erase(nodes[i]); // non-root erases, each a first child or a later sibling
  expect = 2;
  ordered = true;
  while (auto* p = h.pop_expired(instant::max())) {
    ordered = ordered && p->when.ns == expect;
    expect += 2;
  }
  CHECK(ordered);
  CHECK(h.empty());
}

TEST_CASE("time: erasing the root, a middle node or the last node keeps the order") {
  for (std::size_t victim = 0; victim < 7; ++victim) {
    timer_heap h;
    timer_node n[7];
    for (std::size_t i = 0; i < 7; ++i) {
      n[i].when = instant{static_cast<std::int64_t>(10 * (i + 1))};
      h.insert(n[i]);
    }
    // One pop first, so the rest is a tree with depth (not only the root's child list).
    timer_node first;
    first.when = instant{1};
    h.insert(first);
    REQUIRE(h.pop_expired(instant{1}) == &first);
    h.erase(n[victim]);
    CHECK(!n[victim].armed());
    std::int64_t last = -1;
    std::size_t popped = 0;
    while (auto* p = h.pop_expired(instant::max())) {
      CHECK(p != &n[victim]);
      CHECK(p->when.ns > last);
      last = p->when.ns;
      ++popped;
    }
    CHECK_EQ(popped, 6u);
  }
}

TEST_CASE("time: equal deadlines all pop, and a popped node can be inserted again") {
  timer_heap h;
  timer_node a, b, c;
  a.when = b.when = c.when = instant{5};
  h.insert(a);
  h.insert(b);
  h.insert(c);
  int popped = 0;
  while (h.pop_expired(instant{5}))
    ++popped;
  CHECK_EQ(popped, 3);
  a.when = instant{8};
  h.insert(a);
  CHECK(h.next() == instant{8});
}

TEST_CASE("time: random operation sequences agree with a reference model") {
  // The fuzz target's checker (tests/heap_model.hpp) on seeded random bytes.
  std::mt19937 rng(3);
  std::vector<std::uint8_t> ops;
  for (int round = 0; round < 400; ++round) {
    ops.resize(1 + rng() % 600);
    for (auto& b : ops)
      b = static_cast<std::uint8_t>(rng());
    REQUIRE(vtr::time::testing::run_heap_ops(ops));
  }
}

TEST_CASE("time: random inserts and erases pop in the order of a sorted model") {
  timer_heap h;
  std::vector<timer_node> nodes(64);
  std::mt19937 rng(1);
  for (int round = 0; round < 50; ++round) {
    std::vector<timer_node*> model;
    for (auto& n : nodes) {
      n.when = instant{static_cast<std::int64_t>(rng() % 1000)};
      h.insert(n);
      model.push_back(&n);
    }
    for (std::size_t i = 0; i < nodes.size(); ++i)
      if (rng() % 3 == 0) {
        h.erase(nodes[i]);
        std::erase(model, &nodes[i]);
      }
    CHECK_EQ(h.size(), model.size());
    std::ranges::stable_sort(model, {}, [](timer_node* n) { return n->when; });
    const instant cut{500};
    for (auto* expected : model) {
      if (expected->when > cut)
        break;
      auto* got = h.pop_expired(cut);
      REQUIRE(got != nullptr);
      CHECK(got->when == expected->when); // ties may come in any order
    }
    CHECK(h.pop_expired(cut) == nullptr);
    while (h.pop_expired(instant::max()) != nullptr) {
    }
    CHECK(h.empty());
  }
}

TEST_CASE("time: contains() finds every node of its heap and none of another's") {
  // The debug check of erase (VTR_DEBUG_CHECKS, timer_owner_test) rests on this climb.
  timer_heap h, other;
  timer_node ns[40], o[5], loose;
  std::mt19937 rng(7);
  for (auto& n : ns) {
    n.when = instant{static_cast<std::int64_t>(rng() % 1000)};
    h.insert(n);
  }
  for (auto& n : o)
    other.insert(n);
  // Pops reshape the heap (the merge passes), so the climb is checked on several shapes.
  for (int round = 0; round < 4; ++round) {
    for (const auto& n : ns)
      if (n.armed()) {
        CHECK(h.contains(n));
        CHECK(!other.contains(n));
      }
    for (const auto& n : o) {
      CHECK(other.contains(n));
      CHECK(!h.contains(n));
    }
    for (int i = 0; i < 5; ++i)
      (void)h.pop_expired(instant::max());
  }
  CHECK(!h.contains(loose));
  while (h.pop_expired(instant::max()) != nullptr) {
  }
  while (other.pop_expired(instant::max()) != nullptr) {
  }
}

TEST_CASE("time: inserting an armed node panics") {
  CHECK(panics([] {
    timer_heap h;
    timer_node a;
    h.insert(a);
    h.insert(a); // panics
    survived();
  }));
}

TEST_CASE("time: erasing an unarmed node or another heap's root panics") {
  CHECK(panics([] {
    timer_heap h;
    timer_node a;
    h.erase(a); // panics
    survived();
  }));
  CHECK(panics([] {
    timer_heap h, other;
    timer_node a, b;
    h.insert(a);
    other.insert(b);
    h.erase(b); // b is other's root, not h's: panics
    survived();
  }));
}

// tick_scale

TEST_CASE("time: tick_scale's portable 32-bit product matches the 128-bit one, saturation too") {
  using detail::mul_shift32_portable;
  __extension__ using u128 = unsigned __int128;
  const auto reference = [](std::uint64_t a, std::uint64_t b) {
    const u128 v = (static_cast<u128>(a) * b) >> 32;
    return v > ~std::uint64_t{0} ? ~std::uint64_t{0} : static_cast<std::uint64_t>(v);
  };
  constexpr std::uint64_t edges[] = {0,
                                     1,
                                     0xffffffffu,
                                     0x100000000u,
                                     0x100000001u,
                                     0xffffffffffffffffu,
                                     0x8000000000000000u,
                                     0x00000001ffffffffu,
                                     1'000'000'000ull << 32};
  for (auto a : edges)
    for (auto b : edges)
      CHECK_EQ(mul_shift32_portable(a, b), reference(a, b));
  std::mt19937_64 rng(7);
  for (int i = 0; i < 200'000; ++i) {
    // Mixed magnitudes, so products land on both sides of the saturation point.
    const auto a = rng() >> (rng() % 64);
    const auto b = rng() >> (rng() % 64);
    REQUIRE(mul_shift32_portable(a, b) == reference(a, b));
  }
  // The conversions a 20 MHz microcontroller timer uses, in constant evaluation too.
  constexpr auto s = tick_scale::from_hz(20'000'000);
  static_assert(mul_shift32_portable(20'000'000, s.ns_mult) == s.to_ns(20'000'000));
  CHECK_EQ(s.to_ns(20'000'000), 1'000'000'000u); // 50 ns a tick, exact in fixed point
  constexpr auto odd = tick_scale::from_hz(25'000'000 + 7);
  CHECK_EQ(mul_shift32_portable(25'000'007, odd.ns_mult), odd.to_ns(25'000'007));
  CHECK(s.to_ns(s.deadline_tick(1'000'000'000)) >= 1'000'000'000u);
  // to_ticks of one second is within a tick of hz for rates that are not multiples of
  // 1000 (M3 review M3T-9: the old (hz / 1000 << 32) / 1e6 lost up to 999 Hz of it).
  for (const std::uint64_t hz : {25'000'007ull, 19'200'999ull, 1'000'999ull, 3'000'000'001ull}) {
    const auto sc = tick_scale::from_hz(hz);
    const std::uint64_t t = sc.to_ticks(1'000'000'000);
    CHECK(t <= hz && hz - t <= 1);
    CHECK(sc.to_ticks(10'000'000'000ull) + 10 >= 10 * hz);
  }
}
