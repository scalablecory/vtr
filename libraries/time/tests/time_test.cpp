#include <vtr/testing/testing.hpp>
#include <vtr/time/timer_heap.hpp>

#include <algorithm>
#include <random>
#include <vector>

using namespace vtr::time;

static_assert(sizeof(timer_node) == 16);
static_assert(sizeof(duration) == 8 && sizeof(instant) == 8);

TEST_CASE("time: arithmetic and saturation") {
  instant t{100};
  CHECK((t + milliseconds(1)).ns == 1'000'100);
  CHECK((t + duration::max()) == instant::max());
  CHECK((instant{5} - instant{2}) == nanoseconds(3));
  CHECK(seconds(2).count_ms() == 2000);
}

TEST_CASE("time: heap orders, erases and bounds") {
  fixed_timer_heap<64> h;
  std::vector<timer_node> nodes(64);
  std::mt19937 rng(1);
  for (auto& n : nodes) {
    n.when = instant{static_cast<std::int64_t>(rng() % 1000)};
    REQUIRE(h.insert(n));
  }
  timer_node extra;
  CHECK(!h.insert(extra));
  // Erase every third.
  for (std::size_t i = 0; i < nodes.size(); i += 3)
    h.erase(nodes[i]);
  std::int64_t last = -1;
  std::size_t popped = 0;
  while (auto* n = h.pop_expired(instant{1000})) {
    CHECK(n->when.ns >= last);
    CHECK(!n->armed());
    last = n->when.ns;
    ++popped;
  }
  CHECK_EQ(popped, 64u - 22u);
  CHECK(h.empty());
  CHECK(h.next() == instant::max());
}

TEST_CASE("time: pop_expired respects now") {
  fixed_timer_heap<4> h;
  timer_node a, b;
  a.when = instant{10};
  b.when = instant{20};
  REQUIRE(h.insert(b));
  REQUIRE(h.insert(a));
  CHECK(h.next() == instant{10});
  CHECK(h.pop_expired(instant{5}) == nullptr);
  CHECK(h.pop_expired(instant{15}) == &a);
  CHECK(h.pop_expired(instant{15}) == nullptr);
  CHECK(h.pop_expired(instant{20}) == &b);
}
