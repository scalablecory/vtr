// The multicore form: one SPSC ring per core, merged by the drain by instant, ties by
// core, each core's drops reported for that core; and the rings under real threads (one
// producer thread per core, the drain on the test's thread as core 0).
#include "log_fixture.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::message;

namespace {

thread_local std::size_t this_core = 0;

struct three_cores : log::config {
  static constexpr std::size_t cores = 3;
  static constexpr std::size_t ring_records = 4;
  static std::size_t core() noexcept { return this_core; }
};

// A clock the threads share: every read is a new instant.
struct shared_clock {
  std::atomic<std::int64_t> ns{0};
  time::instant now() noexcept { return time::instant{ns.fetch_add(1, std::memory_order_relaxed)}; }
};

// A clock the test sets.
struct set_clock {
  std::int64_t ns = 0;
  time::instant now() noexcept { return time::instant{ns}; }
};

using rec_sink = log::recording_sink<64>;
using L3 = log::logger<three_cores, log::sinks<rec_sink>>;

void log_at(L3& lg, set_clock& clock, std::size_t core, std::int64_t at) {
  this_core = core;
  clock.ns = at;
  lg.info<log::cat::app, "c{core} t{at}">(core, at);
  this_core = 0;
}

} // namespace

TEST_CASE("log cores: the drain merges the rings by instant, ties by core") {
  set_clock clock;
  L3 lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  log_at(lg, clock, 1, 1);
  log_at(lg, clock, 1, 3);
  log_at(lg, clock, 2, 3);
  log_at(lg, clock, 0, 3);
  log_at(lg, clock, 0, 2);
  log_at(lg, clock, 2, 0);
  CHECK_EQ(lg.drain_some(10), 6u);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 6);
  // Core 0 logged t3 before t2: a ring keeps its core's order; the merge takes heads.
  // Heads (3, 1, 3): c1 t1; then (3, 3, 3), a tie: c0 t3; then c0's t2 is a head and the
  // earliest; c2's t0 comes last, behind its own t3.
  const char* expected[] = {"c1 t1", "c0 t3", "c0 t2", "c1 t3", "c2 t3", "c2 t0"};
  for (std::size_t i = 0; i < 6; ++i)
    CHECK_EQ(message(s[i]), std::string(expected[i]));
  CHECK_EQ(s[0].core, 1u);
  CHECK_EQ(s[1].core, 0u);
}

TEST_CASE("log cores: a core's drops are reported for that core, once its ring is empty") {
  set_clock clock;
  L3 lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 6; ++i) // core 1: 4 kept, 2 dropped
    log_at(lg, clock, 1, 10 + i);
  log_at(lg, clock, 2, 5);
  CHECK_EQ(lg.stats().dropped, 2u);
  clock.ns = 30;
  lg.drain_some(10); // every ring empties: the drops, which no record follows, then
  log_at(lg, clock, 1, 50);
  log_at(lg, clock, 0, 40);
  lg.drain_some(10);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 8);
  CHECK_EQ(message(s[0]), std::string("c2 t5"));
  CHECK_EQ(message(s[4]), std::string("c1 t13"));
  CHECK_EQ(message(s[5]), std::string("dropped 2 records on core 1"));
  CHECK_EQ(s[5].core, 1u);
  CHECK_EQ(s[5].at.ns, 30); // when the drain found the rings empty
  // Core 1's next record carries the same drop total: not reported again.
  CHECK_EQ(message(s[6]), std::string("c0 t40"));
  CHECK_EQ(message(s[7]), std::string("c1 t50"));
  CHECK_EQ(lg.stats().drop_reports, 1u);
}

TEST_CASE("log cores: a core's drops are reported at its gap when a record follows") {
  set_clock clock;
  L3 lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 6; ++i) // core 1: 4 kept, 2 dropped
    log_at(lg, clock, 1, 10 + i);
  CHECK_EQ(lg.drain_some(1), 1u); // c1 t10: a slot frees
  log_at(lg, clock, 1, 50);
  lg.drain_some(10);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 6);
  CHECK_EQ(message(s[3]), std::string("c1 t13"));
  CHECK_EQ(message(s[4]), std::string("dropped 2 records on core 1"));
  CHECK_EQ(s[4].at.ns, 50); // the next record's instant
  CHECK_EQ(message(s[5]), std::string("c1 t50"));
}

TEST_CASE("log cores: a group's room and refusal are the calling core's ring's") {
  set_clock clock;
  L3 lg(time::clock_ref(clock), log::sinks<rec_sink>(rec_sink{}));
  for (int i = 0; i < 3; ++i) // core 1: one slot left
    log_at(lg, clock, 1, 10 + i);
  CHECK_EQ(lg.room(), 4u); // core 0's ring
  this_core = 1;
  CHECK_EQ(lg.room(), 1u);
  lg.refuse(2);
  this_core = 2;
  CHECK_EQ(lg.room(), 4u);
  this_core = 0;
  CHECK_EQ(lg.stats().dropped, 2u);
  log_at(lg, clock, 1, 50); // its last slot, carrying the refused group as drops
  lg.drain_some(10);
  const rec_sink& s = lg.sinks().get<0>();
  REQUIRE(s.size() == 5);
  CHECK_EQ(message(s[3]), std::string("dropped 2 records on core 1"));
  CHECK_EQ(s[3].core, 1u);
  CHECK_EQ(message(s[4]), std::string("c1 t50"));
}

namespace {

struct threaded_cores : log::config {
  static constexpr std::size_t cores = 3;
  static constexpr std::size_t ring_records = 16;
  static std::size_t core() noexcept { return this_core; }
};

// Keeps, per core, the last sequence number seen, and counts records and gaps.
struct order_sink {
  std::uint64_t last[3] = {0, 0, 0};
  std::uint64_t seen[3] = {0, 0, 0};
  std::uint64_t reported = 0;
  std::uint64_t out_of_order = 0;
  void write(const log::record& r) noexcept {
    if (r.where == &log::drop_site) {
      reported += r.field(0).value.uint;
      return;
    }
    const std::uint64_t seq = r.field(0).value.uint;
    if (seen[r.core] != 0 && seq <= last[r.core])
      ++out_of_order;
    last[r.core] = seq;
    ++seen[r.core];
  }
};

using threaded_logger = log::logger<threaded_cores, log::sinks<order_sink>>;

void produce(threaded_logger* lg, std::size_t core, std::uint64_t first, std::uint64_t count,
             std::atomic<int>* done) {
  this_core = core;
  for (std::uint64_t i = first; i < first + count; ++i)
    lg->info<log::cat::app, "{seq}">(i);
  done->fetch_add(1);
}

} // namespace

TEST_CASE("log cores: two producer threads and the drain keep each core's order and count") {
  shared_clock clock;
  threaded_logger lg(time::clock_ref(clock), log::sinks<order_sink>(order_sink{}));
  constexpr std::uint64_t per_core = 20000;
  std::atomic<int> done{0};
  std::thread a(produce, &lg, 1, 1, per_core, &done);
  std::thread b(produce, &lg, 2, 1, per_core, &done);
  while (done.load() < 2)
    lg.drain_some(64);
  a.join();
  b.join();
  while (lg.drain_some(64) != 0) {
  }
  // The last drops are stamped on no record: a final record from each core reports them.
  std::atomic<int> tail{0};
  std::thread ta(produce, &lg, 1, per_core + 1, 1, &tail);
  ta.join();
  std::thread tb(produce, &lg, 2, per_core + 1, 1, &tail);
  tb.join();
  while (lg.drain_some(64) != 0) {
  }
  const order_sink& s = lg.sinks().get<0>();
  const log::logger_stats st = lg.stats();
  CHECK_EQ(s.out_of_order, 0u);
  CHECK_EQ(s.seen[1] + s.seen[2] + st.dropped, 2 * per_core + 2);
  CHECK_EQ(s.reported, st.dropped);
  CHECK_EQ(st.written, s.seen[1] + s.seen[2] + st.drop_reports);
}
