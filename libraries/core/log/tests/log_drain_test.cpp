// The drain task on an executor with a clock the test moves: it writes what arrives, wakes
// on a record without a timer, yields every drain_batch records, awaits sending sinks,
// pauses after a failed send, and ends on stop.
#include "log_fixture.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/log/drain.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using log_tests::manual_clock;
using log_tests::message;

namespace {

using rec_sink = log::recording_sink<64>;

// Runs ready tasks and due timers until nothing is left to do now; returns the number of
// resumptions. Bounded, so a spin fails the test instead of hanging it.
std::size_t settle(exec::executor& ex) {
  std::size_t total = 0;
  for (int i = 0; i < 1000; ++i) {
    std::size_t n = ex.fire_timers();
    n += ex.run_ready(1);
    total += n;
    if (n == 0 && !ex.has_ready())
      return total;
  }
  const bool settled = false; // still busy after 1000 steps: a spin
  CHECK(settled);
  return total;
}

struct fixture {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  log::logger<log::config, log::sinks<rec_sink>> lg{time::clock_ref(clock),
                                                    log::sinks<rec_sink>(rec_sink{})};
  rec_sink& sink() { return lg.sinks().get<0>(); }
  fixture() { ex.spawn(log::drain(lg, ex, stop.token()), "drain"); }
  ~fixture() {
    stop.request_cancel();
    settle(ex);
  }
};

} // namespace

TEST_CASE("log drain: a record written before the drain starts is written at its first run") {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  log::logger<log::config, log::sinks<rec_sink>> lg{time::clock_ref(clock),
                                                    log::sinks<rec_sink>(rec_sink{})};
  lg.info<log::cat::app, "early">();
  ex.spawn(log::drain(lg, ex, stop.token()), "drain");
  settle(ex);
  CHECK_EQ(lg.sinks().get<0>().total(), 1u);
  stop.request_cancel();
  settle(ex);
  CHECK_EQ(ex.stats().live_tasks, 0u);
}

TEST_CASE("log drain: an idle drain wakes on a record, with no timer of its own due") {
  fixture f;
  settle(f.ex);
  CHECK_EQ(f.sink().total(), 0u);
  CHECK(f.ex.next_timer() == time::instant::max()); // waits for a record, not a poll
  f.lg.info<log::cat::app, "hello">();
  CHECK(f.ex.has_ready()); // the record woke it
  settle(f.ex);
  REQUIRE(f.sink().total() == 1);
  CHECK_EQ(message(f.sink()[0]), std::string("hello"));
  f.lg.info<log::cat::app, "again">();
  settle(f.ex);
  CHECK_EQ(f.sink().total(), 2u);
}

TEST_CASE("log drain: a burst is written drain_batch records per resumption") {
  fixture f;
  settle(f.ex);
  for (int i = 0; i < 20; ++i)
    f.lg.info<log::cat::app, "{i}">(i);
  f.ex.run_ready(1); // the wake-up: one resumption writes one batch, then yields
  CHECK_EQ(f.sink().total(), log::drain_batch);
  f.ex.run_ready(1);
  CHECK_EQ(f.sink().total(), 2 * log::drain_batch);
  settle(f.ex);
  CHECK_EQ(f.sink().total(), 20u);
  for (std::size_t i = 0; i < 20; ++i)
    CHECK_EQ(f.sink()[i].field(0).value.sint, static_cast<std::int64_t>(i));
}

TEST_CASE("log drain: stop ends an idle drain and leaves later records in the ring") {
  fixture f;
  settle(f.ex);
  f.stop.request_cancel();
  settle(f.ex);
  CHECK_EQ(f.ex.stats().live_tasks, 0u);
  f.lg.info<log::cat::app, "after">(); // no waker left behind: nothing to resume
  CHECK(!f.ex.has_ready());
  CHECK_EQ(f.sink().total(), 0u);
  CHECK_EQ(f.lg.drain_some(5), 1u);
}

namespace {
// A logger as waker_guard sees it: only the waker.
struct waker_logger {
  io::cancel_source* waker = nullptr;
  void set_waker(io::cancel_source* src) noexcept { waker = src; }
};
} // namespace

TEST_CASE("log drain: the waker guard takes the waker back when the wait ends") {
  waker_logger lg;
  io::cancel_source src;
  {
    const log::detail::waker_guard<waker_logger> guard(lg, src);
    CHECK(lg.waker == &src);
  }
  CHECK(lg.waker == nullptr); // a later record cannot wake a source that is gone
}

namespace {

// A sending sink the test steers: each send waits for `release` (a sleep until the
// clock reaches it), then throws when `fail_next` is set.
struct remote_sink {
  exec::executor* ex = nullptr;
  std::vector<std::string>* sent = nullptr;
  int* started = nullptr;
  bool* fail_next = nullptr;
  time::instant* release = nullptr;
  vtr::task<void> send(const log::record& r, io::cancel_token stop) {
    ++*started;
    co_await ex->sleep_until(*release, stop);
    if (*fail_next) {
      *fail_next = false;
      vtr::raise<vtr::io_failure>(vtr::errc::io_failure);
    }
    sent->push_back(message(r));
  }
};

// A type with no write and no send is not a sink.
struct not_a_sink {
  void write(const log::record&) {} // not noexcept
};

struct remote_fixture {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  io::cancel_source stop;
  std::vector<std::string> sent;
  int started = 0;
  bool fail_next = false;
  time::instant release{10};
  using S = log::sinks<rec_sink, remote_sink>;
  log::logger<log::config, S> lg{
      time::clock_ref(clock),
      S(rec_sink{}, remote_sink{&ex, &sent, &started, &fail_next, &release})};
  remote_fixture() { ex.spawn(log::drain(lg, ex, stop.token()), "drain"); }
  ~remote_fixture() {
    stop.request_cancel();
    settle(ex);
  }
  void advance_to(std::int64_t ns) {
    clock.at.ns = ns;
    settle(ex);
  }
};

} // namespace

TEST_CASE("log drain: the sink concepts tell a sending sink, a writing one and neither apart") {
  CHECK(log::sending_sink<remote_sink>);
  CHECK(!log::writing_sink<remote_sink>);
  CHECK(log::writing_sink<rec_sink>);
  CHECK(!log::sending_sink<rec_sink>);
  CHECK(!log::sink<not_a_sink>); // a write that may throw does not qualify
  CHECK(log::sinks<rec_sink, remote_sink>::any_sending);
  CHECK(!log::sinks<rec_sink>::any_sending);
}

TEST_CASE("log drain: a sending sink is awaited; the record stays valid until it completes") {
  remote_fixture f;
  f.lg.info<log::cat::app, "one {n}">(1);
  f.lg.info<log::cat::app, "two">();
  settle(f.ex);
  CHECK_EQ(f.lg.sinks().get<0>().total(), 1u); // written, then the send of "one" waits
  CHECK_EQ(f.started, 1);
  CHECK(f.sent.empty());
  f.advance_to(10);
  REQUIRE(f.sent.size() == 2);
  CHECK_EQ(f.sent[0], std::string("one 1"));
  CHECK_EQ(f.sent[1], std::string("two"));
  CHECK_EQ(f.lg.stats().written, 2u);
}

TEST_CASE("log drain: a failed send is counted, the drain pauses, then goes on") {
  remote_fixture f;
  f.fail_next = true;
  f.lg.info<log::cat::app, "lost">();
  f.lg.info<log::cat::app, "kept">();
  f.advance_to(10);
  CHECK_EQ(f.lg.stats().sink_failures, 1u);
  CHECK(f.sent.empty());
  CHECK_EQ(f.started, 1); // paused: "kept" is not sent yet
  f.advance_to(10 + log::config::failure_pause.ns - 1);
  CHECK_EQ(f.started, 1);
  f.advance_to(10 + log::config::failure_pause.ns);
  REQUIRE(f.sent.size() == 1);
  CHECK_EQ(f.sent[0], std::string("kept"));
  CHECK_EQ(f.lg.sinks().get<0>().total(), 2u); // the writing sink got both
}

TEST_CASE("log drain: while a send waits, callers are never held; a full ring drops") {
  remote_fixture f;
  for (int i = 0; i < 100; ++i)
    f.lg.info<log::cat::app, "{i}">(i);
  CHECK_EQ(f.lg.stats().dropped, 100u - log::config::ring_records);
  f.advance_to(10);
  // The ring empties, and the drops no record follows are reported then.
  REQUIRE(f.sent.size() == log::config::ring_records + 1);
  CHECK_EQ(f.sent[log::config::ring_records], std::string("dropped 36 records on core 0"));
  f.lg.info<log::cat::app, "next">();
  settle(f.ex);
  REQUIRE(f.sent.size() == log::config::ring_records + 2);
  CHECK_EQ(f.sent[log::config::ring_records + 1], std::string("next"));
}

TEST_CASE("log drain: stop cancels a send that is waiting") {
  remote_fixture f;
  f.release = time::instant::max();
  f.lg.info<log::cat::app, "stuck">();
  settle(f.ex);
  CHECK_EQ(f.started, 1);
  f.stop.request_cancel();
  settle(f.ex);
  CHECK_EQ(f.ex.stats().live_tasks, 0u);
}
