// The queue that keeps its type (timer_queue.hpp), and a duration's text (text.hpp).
#include <cstdint>
#include <string_view>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/text.hpp>
#include <vtr/time/timer_queue.hpp>

using namespace vtr;
using time::timer_queue;

namespace {
struct label {
  int number = 0;
};
// The node is not the first base, so a T* and its timer_node* differ.
struct job : label, time::timer_node {
  job(int n, std::int64_t at) : label{n} { when = time::instant{at}; }
};
struct plan { // a queue of a type that is defined later
  timer_queue<struct later> steps;
};
struct later : time::timer_node {};

[[noreturn]] void survived() { testing::exit_child(0); }

constexpr bool reads(time::duration length, std::string_view expected) {
  const time::text text(length);
  return text.view() == expected && std::string_view(text.c_str()) == expected;
}
} // namespace

static_assert(sizeof(timer_queue<job>) == sizeof(time::timer_heap));

TEST_CASE("time queue: first shows the one that is due first and leaves it in") {
  timer_queue<job> q;
  CHECK(q.empty());
  CHECK(q.first() == nullptr);
  CHECK(q.next() == time::instant::max());
  job a(1, 30), b(2, 10), c(3, 20);
  q.insert(a);
  CHECK(q.first() == &a);
  q.insert(b);
  q.insert(c);
  CHECK(q.first() == &b);
  CHECK(q.first() == &b);
  CHECK_EQ(q.size(), 3u);
  CHECK(q.next() == b.when);
  q.erase(b);
  CHECK(!b.armed());
  CHECK(q.first() == &c);
  q.erase(c);
  q.erase(a);
  CHECK(q.empty());
  plan p;
  CHECK(p.steps.first() == nullptr);
}

TEST_CASE("time queue: pop_expired gives the entry itself, and only when it is due") {
  timer_queue<job> q;
  job a(1, 30), b(2, 10);
  q.insert(a);
  q.insert(b);
  CHECK(q.pop_expired(time::instant{9}) == nullptr);
  const job* first = q.pop_expired(time::instant{10});
  REQUIRE(first == &b);
  CHECK_EQ(first->number, 2);
  CHECK(!b.armed());
  CHECK(q.pop_expired(time::instant{29}) == nullptr);
  CHECK(q.pop_expired(time::instant{31}) == &a);
  CHECK(q.pop_expired(time::instant::max()) == nullptr);
}

TEST_CASE("time queue: move sets another time, earlier or later, for the first and any other") {
  timer_queue<job> q;
  job a(1, 10), b(2, 20), c(3, 30);
  q.insert(a);
  q.insert(b);
  q.insert(c);
  q.move(a, time::instant{25}); // the first goes back
  CHECK(q.first() == &b);
  CHECK(a.when == time::instant{25});
  q.move(c, time::instant{5}); // the last comes to the front
  CHECK(q.first() == &c);
  CHECK_EQ(q.size(), 3u);
  CHECK(q.pop_expired(time::instant{100}) == &c);
  CHECK(q.pop_expired(time::instant{100}) == &b);
  CHECK(q.pop_expired(time::instant{100}) == &a);
}

TEST_CASE("time queue: moving one that is not in the queue panics") {
  timer_queue<job> q;
  job a(1, 10);
  CHECK(testing::panics([&] {
    q.move(a, time::instant{20});
    survived();
  }));
}

namespace {
// When a job that was due at `when` is due again, looked at at `now`.
std::int64_t again(std::int64_t when, std::int64_t every, std::int64_t now) {
  timer_queue<job> q;
  job a(1, when);
  q.repeat(a, time::nanoseconds(every), time::instant{now});
  CHECK(q.first() == &a);
  q.erase(a);
  return a.when.ns;
}
} // namespace
TEST_CASE("time queue: repeat sets the next turn after now, in step, without those that are over") {
  CHECK_EQ(again(100, 10, 100), 110); // looked at on time
  CHECK_EQ(again(100, 10, 101), 110);
  CHECK_EQ(again(100, 10, 109), 110);
  CHECK_EQ(again(100, 10, 110), 120); // a turn that is now is over
  CHECK_EQ(again(100, 10, 157), 160); // held up
  CHECK_EQ(again(100, 10, 95), 110);  // before its time: the turn after that one
  CHECK_EQ(again(-7, 10, 0), 3);
}

TEST_CASE("time queue: repeat holds at both ends of time") {
  constexpr std::int64_t most = time::instant::max().ns, least = time::instant::min().ns;
  CHECK_EQ(again(least, 10, most), most); // 2^64 - 1 apart: 5 after a turn, so 5 too far
  CHECK_EQ(again(most - 25, 10, most - 7), most - 5);
  CHECK_EQ(again(most - 5, 10, most - 5), most); // never
  CHECK_EQ(again(0, most, 1), most);
  CHECK_EQ(again(least, most, 0), most - 1);
}

TEST_CASE("time queue: repeat takes an entry that is still in, as well as one taken out") {
  timer_queue<job> q;
  job a(1, 10), b(2, 12);
  q.insert(a);
  q.insert(b);
  q.repeat(a, 5_ns, time::instant{10});
  CHECK_EQ(q.size(), 2u);
  CHECK(q.first() == &b);
  CHECK(q.pop_expired(time::instant{12}) == &b);
  q.repeat(b, 1_ns, time::instant{12});
  CHECK(q.first() == &b);
  CHECK_EQ(q.size(), 2u);
  q.erase(a);
  q.erase(b);
}

TEST_CASE("time queue: repeating every nothing, or less, panics") {
  for (const time::duration every : {0_ns, time::nanoseconds(-1)})
    CHECK(testing::panics([&] {
      timer_queue<job> q;
      job a(1, 10);
      q.repeat(a, every, time::instant{20});
      survived();
    }));
}

TEST_CASE("time text: below a minute, a unit and three decimals of it") {
  static_assert(reads(2500_us, "2.500 ms"));
  CHECK(reads(time::duration::zero(), "0 ns"));
  CHECK(reads(1_ns, "1 ns"));
  CHECK(reads(999_ns, "999 ns"));
  CHECK(reads(1000_ns, "1.000 us"));
  CHECK(reads(1007_ns, "1.007 us"));
  CHECK(reads(999'999_ns, "999.999 us"));
  CHECK(reads(1_ms, "1.000 ms"));
  CHECK(reads(1_s - 1_ns, "999.999 ms"));
  CHECK(reads(1_s, "1.000 s"));
  CHECK(reads(1_s + 42_ms, "1.042 s"));
  CHECK(reads(1_min - 1_ns, "59.999 s"));
}

TEST_CASE("time text: from a minute on, two whole units, and one when the second is 0") {
  CHECK(reads(1_min, "1 min"));
  CHECK(reads(1_min + 999_ms, "1 min"));
  CHECK(reads(26_min + 30_s, "26 min 30 s"));
  CHECK(reads(1_h - 1_ns, "59 min 59 s"));
  CHECK(reads(1_h, "1 h"));
  CHECK(reads(1_h + 59_s, "1 h"));
  CHECK(reads(7_h + 5_min, "7 h 5 min"));
  CHECK(reads(100_h + 59_min + 59_s, "100 h 59 min"));
}

TEST_CASE("time text: a negative duration has a sign, and the ends of time fit") {
  CHECK(reads(0_ns - 1_ns, "-1 ns"));
  CHECK(reads(0_ns - 1500_ns, "-1.500 us"));
  CHECK(reads(0_ns - 90_s, "-1 min 30 s"));
  CHECK(reads(time::duration::max(), "2562047 h 47 min"));
  CHECK(reads(time::duration::min(), "-2562047 h 47 min"));
}
