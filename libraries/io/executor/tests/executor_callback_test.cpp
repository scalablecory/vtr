// exec::callback: an answer or a stop, whichever comes first, and a limit, a race and a scope
// around a program's own event source (callback.hpp). What `done` itself does is in coro's
// coro_callback_test.cpp.
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/callback.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;
using done_type = callback_done<int>;

namespace {

// A program's own source of answers: it holds what it was given until it calls, or until it
// is told to forget.
struct shop {
  std::map<int, std::function<void(int)>> questions;
  int asked = 0;
  int ask(std::function<void(int)> answer) {
    questions.emplace(++asked, std::move(answer));
    return asked;
  }
  void answer(int id, int cents) {
    if (auto one = questions.extract(id))
      one.mapped()(cents);
  }
};
struct fixture {
  sim::world world;
  exec::executor ex{time::clock_ref(world)};
  shop store;
  void run(task<void> work) { exec::run(ex, std::move(work), world); }
  [[nodiscard]] std::int64_t now_ms() { return (ex.now() - time::instant{}).ns / 1'000'000; }
};

auto price(fixture& f, io::cancel_token stop) {
  return exec::callback<int>(f.ex, stop, [&f](done_type done) {
    const int id = f.store.ask([done](int cents) { done(cents); });
    return [&f, id]() noexcept { f.store.questions.erase(id); };
  });
}
task<void> answer_at(fixture& f, int ms, int id, int cents) {
  co_await f.ex.sleep_for(milliseconds(ms));
  f.store.answer(id, cents);
}

struct outcome {
  std::optional<int> cents;
  std::optional<io::error> error;
  std::int64_t at_ms = -1;
};
task<void> keep(fixture& f, outcome& out, io::cancel_token stop) {
  const io::result<int> got = co_await price(f, stop);
  if (got)
    out.cents = *got;
  else
    out.error = got.error();
  out.at_ms = f.now_ms();
}
} // namespace

TEST_CASE("exec callback: an answer that comes before the stop is the result") {
  fixture f;
  io::cancel_source stop;
  outcome out;
  start_detached(keep(f, out, stop.token()));
  f.run([](fixture& all, io::cancel_source& source) -> task<void> {
    co_await answer_at(all, 10, 1, 1299);
    source.request_cancel(); // at the same moment, but after it
    co_await all.ex.yield();
  }(f, stop));
  CHECK_EQ(out.cents.value_or(0), 1299);
  CHECK(!out.error.has_value());
  CHECK_EQ(out.at_ms, 10);
}

TEST_CASE("exec callback: a stop gives canceled, takes the question back, and a late answer is "
          "dropped") {
  fixture f;
  io::cancel_source stop;
  outcome out;
  start_detached(keep(f, out, stop.token()));
  CHECK_EQ(f.store.questions.size(), std::size_t{1});
  const auto late = f.store.questions.begin()->second; // one that forgets nothing
  stop.request_cancel();
  CHECK_EQ(f.store.questions.size(), std::size_t{0});
  CHECK(!out.error.has_value()); // not inside the stop: at the executor's next turn
  late(5);
  f.run([](fixture& all) -> task<void> { co_await all.ex.yield(); }(f));
  CHECK(out.error == io::error::canceled);
  CHECK(!out.cents.has_value());
}

TEST_CASE("exec callback: with the stop there already, nobody is asked") {
  fixture f;
  io::cancel_source stop;
  stop.request_cancel();
  outcome out;
  start_detached(keep(f, out, stop.token()));
  CHECK(out.error == io::error::canceled);
  CHECK_EQ(f.store.asked, 0);
}

namespace {
// `begin` itself stops, with or without an answer.
task<void> stops_within(fixture& f, io::cancel_source& stop, bool answers, int& undone,
                        outcome& out) {
  const auto got = co_await exec::callback<int>(f.ex, stop.token(), [&](auto done) {
    if (answers)
      done(3);
    stop.request_cancel();
    return [&undone]() noexcept { ++undone; };
  });
  if (got)
    out.cents = *got;
  else
    out.error = got.error();
}
} // namespace
TEST_CASE("exec callback: a stop within begin undoes it, but not once it is answered") {
  fixture f;
  int undone = 0;
  io::cancel_source first, second;
  outcome stopped, answered;
  start_detached(stops_within(f, first, false, undone, stopped));
  CHECK(stopped.error == io::error::canceled);
  CHECK_EQ(undone, 1);
  start_detached(stops_within(f, second, true, undone, answered));
  CHECK_EQ(answered.cents.value_or(0), 3);
  CHECK_EQ(undone, 1);
}

namespace {
task<void> ring(fixture& f, io::cancel_token stop, callback_done<void>& bell, std::string& log) {
  try {
    const io::result<void> rang =
        co_await exec::callback(f.ex, stop, [&](auto done) { bell = done; });
    log += rang ? "rang " : "stopped ";
  } catch (const connection_failure& e) {
    log += "failed ";
  }
}
} // namespace
TEST_CASE("exec callback: an answer without a value, and a failure, which is thrown") {
  fixture f;
  std::string log;
  callback_done<void> bell{{}};
  const auto turn = [&] { f.run([](fixture& all) -> task<void> { co_await all.ex.yield(); }(f)); };
  start_detached(ring(f, {}, bell, log));
  bell();
  CHECK_EQ(log, std::string()); // not inside `done`
  turn();
  CHECK_EQ(log, std::string("rang "));
  start_detached(ring(f, {}, bell, log));
  bell.fail(connection_failure(errc::timed_out));
  turn();
  CHECK_EQ(log, std::string("rang failed "));
}

namespace {
struct fragile { // a value that cannot be made
  explicit fragile(int /*n*/) { throw connection_failure(errc::no_space); }
};
task<void> wait_fragile(fixture& f, callback_done<fragile>& source, bool& failed) {
  try {
    (void)co_await exec::callback<fragile>(f.ex, {}, [&](auto done) { source = done; });
  } catch (const connection_failure& e) {
    failed = e.code() == errc::no_space;
  }
}
} // namespace
TEST_CASE("exec callback: an answer that cannot be made is thrown from the await") {
  fixture f;
  callback_done<fragile> source{{}};
  bool failed = false, thrown_at_the_source = false;
  start_detached(wait_fragile(f, source, failed));
  try {
    source(1);
  } catch (const connection_failure&) {
    thrown_at_the_source = true;
  }
  CHECK(!thrown_at_the_source);
  f.run([](fixture& all) -> task<void> { co_await all.ex.yield(); }(f));
  CHECK(failed);
}

TEST_CASE("exec callback: destroyed while it waits, or with its answer not yet taken, it leaves "
          "nothing") {
  fixture f;
  io::cancel_source stop;
  outcome out;
  auto waiting = make_detached(keep(f, out, stop.token()));
  waiting.resume();
  waiting.destroy();
  CHECK_EQ(f.store.questions.size(), std::size_t{0});
  stop.request_cancel(); // nobody hears of it

  io::cancel_source other;
  auto answered = make_detached(keep(f, out, other.token()));
  answered.resume();
  f.store.answer(2, 7);
  answered.destroy();
  f.run([](fixture& all) -> task<void> { co_await all.ex.yield(); }(f));
  CHECK_EQ(out.at_ms, -1);
}

TEST_CASE("exec callback: a limit, a race and a scope stop it") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    const auto limited =
        co_await io::within(all.ex, milliseconds(20), [&](auto stop) { return price(all, stop); });
    CHECK(!limited.has_value());
    CHECK(limited.error() == io::error::timed_out);
    CHECK_EQ(all.now_ms(), 20);

    outcome slow, quick;
    const auto ask = [&](outcome& out) {
      return [&all, &out](io::cancel_token stop) { return keep(all, out, stop); };
    };
    start_detached(answer_at(all, 5, 3, 450)); // the second question of the race
    co_await exec::when_any(ask(slow), ask(quick));
    CHECK_EQ(quick.cents.value_or(0), 450);
    CHECK(slow.error == io::error::canceled);
    CHECK_EQ(all.now_ms(), 25);

    outcome in_scope;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(keep(all, in_scope, scope.token()));
      scope.cancel();
    });
    CHECK(in_scope.error == io::error::canceled);
  }(f));
  CHECK_EQ(f.store.questions.size(), std::size_t{0});
}
