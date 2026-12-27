// log::queued_sink (vtr/log/queued.hpp): a slow sending sink behind a queue of its own
// drops alone, the writing sinks beside it and the logger's ring losing nothing; the
// notice of its drops goes where the gap is; a send that throws is counted and paused after.

#include "log_fixture.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/queued.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;

namespace {

// A sending sink as slow as a UART: each send takes `each` on the executor's clock, then
// keeps the record's message. A record whose message is "boom" throws instead.
struct slow_sink {
  exec::executor* ex;
  std::vector<std::string>* sent;
  time::duration each = time::milliseconds(10);
  vtr::task<void> send(const log::record& rec, io::cancel_token stop) {
    co_await io::pause_until(*ex, ex->now() + each, stop);
    std::string text = log_tests::message(rec);
    if (text == "boom")
      raise<io_failure>(errc::io_failure);
    sent->push_back(static_cast<std::string&&>(text));
  }
};
static_assert(log::sending_sink<slow_sink>);

using queued = log::queued_sink<slow_sink>;
static_assert(log::writing_sink<queued>);
using fast = log::recording_sink<256>;

// Runs ready tasks and due timers until nothing is left to do now. Bounded, so a spin
// fails the test instead of hanging it.
void settle(exec::executor& ex) {
  for (int i = 0; i < 10000; ++i) {
    std::size_t n = ex.fire_timers();
    n += ex.run_ready(1);
    if (n == 0 && !ex.has_ready())
      return;
  }
  const bool settled = false; // still busy after 10000 steps: a spin
  CHECK(settled);
}

// Moves the clock to each timer in turn until none is armed or `steps` were taken.
void run_timers(manual_clock& clock, exec::executor& ex, int steps = 1000) {
  settle(ex);
  for (int taken = 0; taken < steps && ex.next_timer() != time::instant::max(); ++taken) {
    clock.at = ex.next_timer();
    settle(ex);
  }
}

// The slow sink, saying it prints nothing for a record whose message is "skip" (as a
// console does for a status: console_sink::prints).
struct picky_sink : slow_sink {
  [[nodiscard]] bool prints(const log::record& rec) const noexcept {
    return log_tests::message(rec) != "skip";
  }
};
static_assert(log::sending_sink<picky_sink>);

// The slow sink (`Sink`) behind a queue of `Slots` records, and a fast writing sink after it.
template <std::size_t Slots, class Sink = slow_sink>
struct queued_fixture {
  using queue_type = log::queued_sink<Sink>;
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  std::vector<std::string> sent;
  std::array<log::record, Slots> slots;
  log::logger<log::config, log::sinks<queue_type, fast>> lg{
      time::clock_ref(clock),
      log::sinks<queue_type, fast>(queue_type(make_sink(), std::span<log::record>(slots)), fast{})};
  Sink make_sink() {
    Sink sink{};
    sink.ex = &ex;
    sink.sent = &sent;
    return sink;
  }
  queued_fixture() {
    ex.spawn(log::drain(lg, ex, stop.token()), "drain");
    ex.spawn(console().run(ex, stop.token()), "queued");
  }
  ~queued_fixture() {
    stop.request_cancel();
    settle(ex);
  }
  queue_type& console() { return lg.sinks().template get<0>(); }
  fast& display() { return lg.sinks().template get<1>(); }
};

// The same two sinks, the slow one awaited by the drain itself.
struct direct_fixture {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  std::vector<std::string> sent;
  log::logger<log::config, log::sinks<slow_sink, fast>> lg{
      time::clock_ref(clock), log::sinks<slow_sink, fast>(slow_sink{&ex, &sent}, fast{})};
  direct_fixture() { ex.spawn(log::drain(lg, ex, stop.token()), "drain"); }
  ~direct_fixture() {
    stop.request_cancel();
    settle(ex);
  }
  fast& display() { return lg.sinks().get<1>(); }
};

// A burst of `rounds` times `each` records, the drain run between rounds with no time
// passing: more than the logger's ring holds, never more than it holds at once.
constexpr int rounds = 12;
constexpr int each = 8;
static_assert(rounds * each > static_cast<int>(log::config::ring_records));
static_assert(each <= static_cast<int>(log::config::ring_records));

template <class Fixture>
void burst(Fixture& f) {
  for (int r = 0; r < rounds; ++r) {
    for (int i = 0; i < each; ++i)
      f.lg.template info<log::cat::app, "r{n}">(r * each + i);
    settle(f.ex);
  }
}

} // namespace

TEST_CASE("log queued: a slow sink awaited by the drain makes the logger's ring drop records "
          "for the fast sink beside it") {
  direct_fixture f;
  burst(f);
  run_timers(f.clock, f.ex);
  CHECK(f.lg.stats().dropped > 0);
  CHECK(f.display().total() < static_cast<std::uint64_t>(rounds * each));
}

TEST_CASE("log queued: behind its queue only the slow sink drops; the fast sink and the "
          "logger's ring lose nothing") {
  queued_fixture<4> f;
  burst(f);
  CHECK_EQ(f.lg.stats().dropped, 0u);
  CHECK_EQ(f.display().total(), static_cast<std::uint64_t>(rounds * each));
  run_timers(f.clock, f.ex);
  const std::uint64_t lost = rounds * each - 4;
  CHECK_EQ(f.console().dropped(), lost);
  CHECK_EQ(f.console().queued(), 0u);
  REQUIRE(f.sent.size() == 5u);
  CHECK_EQ(f.sent[0], "r0");
  CHECK_EQ(f.sent[3], "r3");
  // No record came after the gap: the notice goes out once the queue is empty.
  CHECK_EQ(f.sent[4], "dropped " + std::to_string(lost) + " records: this sink fell behind");
}

TEST_CASE("log queued: the notice of a gap goes out where the gap is, before the first record "
          "queued after it") {
  queued_fixture<2> f;
  f.lg.info<log::cat::app, "a">();
  f.lg.info<log::cat::app, "b">();
  f.lg.info<log::cat::app, "c">(); // the queue holds a and b: dropped
  settle(f.ex);
  CHECK_EQ(f.console().dropped(), 1u);
  f.clock.at = f.ex.next_timer(); // a's send ends
  settle(f.ex);
  REQUIRE(f.sent.size() == 1u);
  f.lg.info<log::cat::app, "d">(); // queued after the gap, behind b
  run_timers(f.clock, f.ex);
  const std::vector<std::string> want{"a", "b", "dropped 1 records: this sink fell behind", "d"};
  CHECK(f.sent == want);
  CHECK_EQ(f.display().total(), 4u);
}

TEST_CASE("log queued: a send that throws is counted, loses that record for this sink only, "
          "and the next goes out a pause later") {
  queued_fixture<4> f;
  f.lg.info<log::cat::app, "boom">();
  f.lg.info<log::cat::app, "after">();
  settle(f.ex);
  f.clock.at = f.ex.next_timer(); // boom's send ends, and throws
  settle(f.ex);
  CHECK_EQ(f.console().failures(), 1u);
  CHECK(f.sent.empty());
  CHECK(f.ex.next_timer() == f.clock.at + log::queued_failure_pause);
  run_timers(f.clock, f.ex);
  const std::vector<std::string> want{"after"};
  CHECK(f.sent == want);
  CHECK_EQ(f.display().total(), 2u);
  CHECK_EQ(f.lg.stats().sink_failures, 0u); // the drain saw no sending sink
}

// A burst into a queue of two: two records the sink prints, each after three it does not.
template <class Fixture>
void skips_between(Fixture& f) {
  for (int i = 0; i < 3; ++i)
    f.lg.template info<log::cat::app, "skip">();
  f.lg.template info<log::cat::app, "a">();
  for (int i = 0; i < 3; ++i)
    f.lg.template info<log::cat::app, "skip">();
  f.lg.template info<log::cat::app, "b">();
  run_timers(f.clock, f.ex);
}

TEST_CASE("log queued: a record the sending sink prints nothing for takes no slot, so a "
          "burst of them drops nothing") {
  queued_fixture<2, picky_sink> f;
  skips_between(f);
  const std::vector<std::string> want{"a", "b"};
  CHECK(f.sent == want);
  CHECK_EQ(f.console().dropped(), 0u);
  CHECK_EQ(f.display().total(), 8u); // the sink beside it has every record
}

TEST_CASE("log queued: a sink with no say over its records has each queued, so the same "
          "burst drops") {
  queued_fixture<2> f;
  skips_between(f);
  CHECK(f.console().dropped() > 0u);
  CHECK(f.sent.size() < 8u);
  CHECK_EQ(f.display().total(), 8u);
}
