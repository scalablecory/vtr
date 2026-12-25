// exec::when_any, exec::first_answer and exec::when_all with calls: each cell of their
// tables, stops from outside, refused memory, and destruction (when_any.hpp, when_all.hpp).
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using time::milliseconds;
using frames_type = vtr::testing::counting_frames;
using io::cancel_token;

namespace {

struct fixture {
  sim::world world;
  exec::executor ex{time::clock_ref(world)};
  int stopped = 0; // the tasks that were asked to stop before their time
  void run(task<void> work) { exec::run(ex, std::move(work), world); }
  [[nodiscard]] std::int64_t now_ms() { return (ex.now() - time::instant{}).ns / 1'000'000; }
};

// Each ends after `ms`, or when it is asked to.
task<bool> says(fixture& f, int ms, bool answer, cancel_token stop) {
  if (!co_await f.ex.sleep_for(milliseconds(ms), stop)) {
    ++f.stopped;
    co_return false;
  }
  co_return answer;
}
task<bool> throws(fixture& f, int ms, const char* what, cancel_token stop) {
  if (co_await f.ex.sleep_for(milliseconds(ms), stop))
    throw std::runtime_error(what);
  ++f.stopped;
  co_return false;
}
task<void> waits(fixture& f, int ms, cancel_token stop) {
  if (!co_await f.ex.sleep_for(milliseconds(ms), stop))
    ++f.stopped;
}
using number = io::outcome<int>;
task<number> asks(fixture& f, int ms, number what, cancel_token stop) {
  if (const auto slept = co_await f.ex.sleep_for(milliseconds(ms), stop); !slept)
    co_return std::unexpected(slept.error());
  co_return what;
}

// What a race gave, as values to check.
struct ending {
  std::size_t index = 77;
  bool won = false, value = false;
  std::string thrown;
  std::int64_t at_ms = -1;
};
template <class Race>
task<void> watch(fixture& f, Race race, ending& out) {
  try {
    const auto got = co_await race();
    out.index = got.index;
    out.won = bool(got);
    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(got.value)>, bool>)
      out.value = got.value;
  } catch (const std::exception& e) {
    out.thrown = e.what();
  }
  out.at_ms = f.now_ms();
}
template <class Race>
ending ended(fixture& f, Race race) {
  ending out;
  f.run(watch(f, race, out));
  return out;
}
} // namespace

TEST_CASE("when_any: the first to end wins, with its value, and the others are stopped") {
  for (const bool value : {true, false}) { // a no wins too
    fixture f;
    const ending got = ended(f, [&] {
      return exec::when_any([&](auto stop) { return says(f, 30, true, stop); },
                            [&](auto stop) { return says(f, 10, value, stop); });
    });
    CHECK_EQ(got.index, 1u);
    CHECK(got.won);
    CHECK_EQ(got.value, value);
    CHECK_EQ(got.at_ms, 10);
    CHECK_EQ(f.stopped, 1);
  }
}

TEST_CASE("first_answer: a no leaves the race open, and the first answer wins") {
  fixture f;
  const ending got = ended(f, [&] {
    return exec::first_answer([&](auto stop) { return says(f, 5, false, stop); },
                              [&](auto stop) { return says(f, 30, true, stop); },
                              [&](auto stop) { return says(f, 20, true, stop); });
  });
  CHECK_EQ(got.index, 2u);
  CHECK(got.won);
  CHECK(got.value);
  CHECK_EQ(got.at_ms, 20);
  CHECK_EQ(f.stopped, 1);
}

TEST_CASE("when_any: a failure ends the race and is thrown when all have ended") {
  fixture f;
  const ending got = ended(f, [&] {
    return exec::when_any([&](auto stop) { return throws(f, 5, "bad", stop); },
                          [&](auto) { return says(f, 20, true, {}); }, // it cannot be stopped
                          [&](auto stop) { return says(f, 30, true, stop); });
  });
  CHECK_EQ(got.thrown, std::string("bad"));
  CHECK_EQ(got.at_ms, 20);
  CHECK_EQ(f.stopped, 1);

  fixture quick;
  const ending soon = ended(quick, [&] {
    return exec::when_any([&](auto stop) { return throws(quick, 5, "bad", stop); },
                          [&](auto stop) { return says(quick, 30, true, stop); });
  });
  CHECK_EQ(soon.thrown, std::string("bad"));
  CHECK_EQ(soon.at_ms, 5); // it was the failure that stopped the other
}

TEST_CASE("first_answer: a failure leaves the race open, and is thrown only when nobody won") {
  fixture f;
  const auto bad = [&](auto stop) { return throws(f, 5, "bad", stop); };
  const auto worse = [&](auto stop) { return throws(f, 15, "worse", stop); };
  const auto no = [&](auto stop) { return says(f, 1, false, stop); };
  const auto yes = [&](auto stop) { return says(f, 20, true, stop); };
  ending got = ended(f, [&] { return exec::first_answer(bad, yes, worse); });
  CHECK_EQ(got.thrown, std::string());
  CHECK_EQ(got.index, 1u);
  CHECK(got.won);
  got = ended(f, [&] { return exec::first_answer(worse, no, bad); });
  CHECK_EQ(got.thrown, std::string("bad")); // the first that failed
  got = ended(f, [&] { return exec::first_answer(no, no); });
  CHECK_EQ(got.thrown, std::string());
  CHECK(!got.won);
  CHECK_EQ(got.index, 0u);
}

TEST_CASE("first_answer: without a winner the first no can be read") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    const auto got = co_await exec::first_answer(
        [&](auto stop) {
          return asks(all, 9, std::unexpected(io::error::connection_refused), stop);
        },
        [&](auto stop) {
          return asks(all, 4, std::unexpected(io::error::connection_reset), stop);
        });
    CHECK(!got);
    CHECK_EQ(got.index, 1u);
    REQUIRE(!got.value);
    CHECK(got.value.error() == io::error::connection_reset);
  }(f));
}

TEST_CASE("a race of tasks that return nothing gives the index, and one of different types a "
          "variant") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    const auto first = co_await exec::when_any([&](auto stop) { return waits(all, 9, stop); },
                                               [&](auto stop) { return waits(all, 4, stop); });
    static_assert(std::is_same_v<decltype(first.value), nothing>);
    CHECK(first);
    CHECK_EQ(first.index, 1u);
    const auto either = co_await exec::when_any([&](auto stop) { return waits(all, 9, stop); },
                                                [&](auto stop) { return asks(all, 4, 42, stop); });
    static_assert(std::is_same_v<decltype(either.value), std::variant<nothing, number>>);
    REQUIRE(either.value.index() == 1);
    CHECK(std::get<1>(either.value) == number{42});
    // Two of one type and one of another: the alternative is the call's place.
    const auto three =
        co_await exec::first_answer([&](auto stop) { return says(all, 1, false, stop); },
                                    [&](auto stop) { return asks(all, 4, 42, stop); },
                                    [&](auto stop) { return says(all, 3, true, stop); });
    REQUIRE(three.value.index() == 2);
    CHECK(std::get<2>(three.value));
  }(f));
}

namespace {
// Finishes after `ms` whatever its token says.
task<bool> finishes(fixture& f, int ms) {
  co_await f.ex.sleep_for(milliseconds(ms));
  co_return true;
}
} // namespace

TEST_CASE("a race that is stopped from outside has no winner, but for one that finished and "
          "can say so") {
  for (const bool any : {true, false}) {
    fixture f;
    const auto race = [&](cancel_token stop, auto... call) {
      ending out;
      if (any)
        f.run(watch(f, [&] { return exec::when_any(stop, call...); }, out));
      else
        f.run(watch(f, [&] { return exec::first_answer(stop, call...); }, out));
      return out;
    };
    const auto tick = [&](auto stop) { return waits(f, 30, stop); };
    const auto yes = [&](auto stop) { return says(f, 30, true, stop); };
    const auto stubborn = [&](auto) { return finishes(f, 20); };
    {
      io::cancel_source quit;
      const exec::executor::deadline at(f.ex, quit, f.ex.now() + milliseconds(7));
      CHECK(!race(quit.token(), tick, tick).won); // a task<void> cannot say that it finished
    }
    {
      io::cancel_source quit;
      const exec::executor::deadline at(f.ex, quit, f.ex.now() + milliseconds(7));
      const ending got = race(quit.token(), yes, stubborn);
      CHECK(got.won);
      CHECK_EQ(got.index, 1u);
    }
    io::cancel_source before;
    before.request_cancel();
    CHECK(!race(before.token(), yes, yes).won);
  }
}

namespace {
task<number> resolves(fixture& f, cancel_token stop) {
  const auto got = co_await exec::first_answer(
      stop, [&](auto each) { return asks(f, 50, 1, each); },
      [&](auto each) { return asks(f, 60, 2, each); });
  co_return got.value;
}
} // namespace

TEST_CASE("a race in a limit is stopped by it, and its canceled is timed_out") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    const number got = co_await io::within(all.ex, milliseconds(8),
                                           [&](auto stop) { return resolves(all, stop); });
    REQUIRE(!got);
    CHECK(got.error() == io::error::timed_out);
    CHECK_EQ(all.now_ms(), 8);
  }(f));
}

// ---- exec::when_all

namespace {
task<std::unique_ptr<int>> boxed(fixture& f, int ms, int value) {
  co_await f.ex.sleep_for(milliseconds(ms));
  co_return std::make_unique<int>(value);
}
} // namespace

TEST_CASE("exec::when_all gives the results in the order of its calls, a no among them") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    const auto [box, waited, said] = co_await exec::when_all(
        [&](auto) { return boxed(all, 9, 5); }, [&](auto stop) { return waits(all, 7, stop); },
        [&](auto stop) { return says(all, 1, false, stop); });
    static_assert(std::is_same_v<decltype(waited), const nothing>);
    CHECK_EQ(*box, 5);
    CHECK(!said);
    CHECK_EQ(all.stopped, 0); // a no stops nobody
    CHECK_EQ(all.now_ms(), 9);
    static_assert(std::is_void_v<decltype(exec::when_all([&](auto stop) {
                                            return waits(all, 7, stop);
                                          }).await_resume())>);
  }(f));
}

TEST_CASE("exec::when_all: a failure stops the others and is thrown when all have ended") {
  for (const bool gives : {false, true}) {
    fixture f;
    std::string thrown;
    const auto failing = [](fixture& all, bool results, std::string& out) -> task<void> {
      const auto fails = [&](auto) -> task<void> {
        return [](fixture& g) -> task<void> {
          co_await g.ex.sleep_for(milliseconds(3));
          throw std::runtime_error("bad");
        }(all);
      };
      const auto tick = [&](auto stop) { return waits(all, 30, stop); };
      const auto yes = [&](auto stop) { return says(all, 30, true, stop); };
      try {
        if (results)
          (void)co_await exec::when_all(yes, fails, yes);
        else
          co_await exec::when_all(tick, fails, tick);
      } catch (const std::runtime_error& e) {
        out = e.what();
      }
    };
    f.run(failing(f, gives, thrown));
    CHECK_EQ(thrown, std::string("bad"));
    CHECK_EQ(f.stopped, 2);
    CHECK_EQ(f.now_ms(), 3);
  }
}

TEST_CASE("exec::when_all: the program's token stops all, and the await ends normally") {
  fixture f;
  f.run([](fixture& all) -> task<void> {
    io::cancel_source quit;
    const exec::executor::deadline at(all.ex, quit, all.ex.now() + milliseconds(5));
    const auto [slow, quick] = co_await exec::when_all(
        quit.token(), [&](auto stop) { return says(all, 30, true, stop); },
        [&](auto stop) { return says(all, 1, true, stop); });
    CHECK(!slow);
    CHECK(quick);
    CHECK_EQ(all.now_ms(), 5);
  }(f));
}

// ---- refused memory, a call that throws, and destruction, of all three

namespace {
task<bool> framed(std::allocator_arg_t, frames_type&, fixture& f, int& ran, cancel_token stop) {
  ++ran;
  co_return bool(co_await f.ex.sleep_for(milliseconds(1), stop));
}
enum class form { when_any, first_answer, when_all };
constexpr form forms[] = {form::when_any, form::first_answer, form::when_all};

task<void> of_three(std::allocator_arg_t, frames_type& frames, fixture& f, form which, int& ran,
                    bool& refused) {
  const auto one = [&](auto stop) { return framed(std::allocator_arg, frames, f, ran, stop); };
  try {
    if (which == form::when_any)
      (void)co_await exec::when_any(std::allocator_arg, frames, {}, one, one, one);
    else if (which == form::first_answer)
      (void)co_await exec::first_answer(std::allocator_arg, frames, {}, one, one, one);
    else
      (void)co_await exec::when_all(std::allocator_arg, frames, {}, one, one, one);
  } catch (const out_of_space&) {
    refused = true;
  }
}
} // namespace

TEST_CASE("each takes its frames from the memory it is given, and one refused runs no task") {
  for (const form which : forms)
    for (std::size_t given = 1; given <= 7; ++given) {
      fixture f;
      frames_type frames;
      frames.refuse_after = given;
      frames.refusals = 1;
      int ran = 0;
      bool refused = false;
      f.run(of_three(std::allocator_arg, frames, f, which, ran, refused));
      CHECK_EQ(refused, given < 7); // its own, and two for each task
      CHECK_EQ(ran, given < 7 ? 0 : 3);
      CHECK_EQ(frames.in_use(), 0u);
      CHECK_EQ(f.ex.armed_timers(), 0u);
    }
}

TEST_CASE("a call that throws is thrown from the await, and no task has run") {
  fixture f;
  int ran = 0;
  frames_type frames;
  std::string thrown;
  f.run([](fixture& all, frames_type& from, int& count, std::string& out) -> task<void> {
    const auto one = [&](auto stop) { return framed(std::allocator_arg, from, all, count, stop); };
    const auto broken = [&](auto stop) -> task<bool> {
      if (!stop.requested())
        throw std::runtime_error("no such host");
      return one(stop);
    };
    try {
      (void)co_await exec::when_any(one, broken);
    } catch (const std::runtime_error& e) {
      out = e.what();
    }
    try {
      (void)co_await exec::when_all(one, broken);
    } catch (const std::runtime_error& e) {
      out += e.what();
    }
  }(f, frames, ran, thrown));
  CHECK_EQ(thrown, std::string("no such hostno such host"));
  CHECK_EQ(ran, 0);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("destroying a coroutine that waits for one of them destroys its tasks and their "
          "timers") {
  for (const form which : forms) {
    fixture f;
    frames_type frames;
    int ran = 0;
    bool refused = false;
    const auto waiting =
        make_detached(of_three(std::allocator_arg, frames, f, which, ran, refused));
    waiting.resume();
    CHECK_EQ(ran, 3);
    CHECK_EQ(f.ex.armed_timers(), 3u);
    waiting.destroy();
    CHECK_EQ(f.ex.armed_timers(), 0u);
    CHECK_EQ(frames.in_use(), 0u);
  }
}
