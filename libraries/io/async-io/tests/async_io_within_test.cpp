// io::within over operations and a clock that the test ends by hand.
#include <coroutine>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/within.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using io::cancel_source;
using io::cancel_token;

namespace {

constexpr time::duration limit = time::milliseconds(100);

// A clock whose deadlines fire when the test moves it, in the order they were made.
struct hand_time {
  struct deadline {
    deadline(hand_time& time, cancel_source& source, time::instant at) noexcept
        : time_(&time), source_(&source), at_(at) {
      time.armed.push_back(this);
    }
    deadline(const deadline&) = delete;
    deadline& operator=(const deadline&) = delete;
    ~deadline() { std::erase(time_->armed, this); }

    hand_time* time_;
    cancel_source* source_;
    time::instant at_;
  };
  struct sleep {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    io::outcome<void> await_resume() noexcept { return {}; }
  };

  [[nodiscard]] time::instant now() const noexcept { return now_; }
  sleep sleep_until(time::instant, cancel_token) noexcept { return {}; }
  void advance(time::duration by) {
    now_ += by;
    const auto due = armed;
    for (auto* d : due)
      if (d->at_ <= now_)
        d->source_->request_cancel();
  }

  std::vector<deadline*> armed;
  time::instant now_{1'000'000};
};
static_assert(io::timer_service<hand_time>);

// An operation that the test ends. Asked to stop, it notes that and goes on until then, as a
// transfer does that the hardware has begun.
template <class R>
struct hand_operation {
  struct awaiter : io::cancel_registration {
    awaiter(hand_operation& owner, cancel_token stop) noexcept : of(&owner), token(stop) {}
    bool await_ready() noexcept { return of->ready; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      of->waiter = h;
      if (token.requested())
        of->asked_to_stop = true;
      token.register_callback(*this, [](cancel_registration* r) noexcept {
        static_cast<awaiter*>(r)->of->asked_to_stop = true;
      });
    }
    R await_resume() {
      if (of->fails)
        throw std::runtime_error("the device is gone");
      return std::move(of->result);
    }
    hand_operation* of;
    cancel_token token;
  };
  awaiter start(cancel_token stop) noexcept { return {*this, stop}; }
  void end(R with) {
    result = std::move(with);
    std::exchange(waiter, {}).resume();
  }

  R result{};
  std::coroutine_handle<> waiter{};
  bool ready = false, asked_to_stop = false, fails = false;
};

// A result with a code of its own, as dns::result is one.
enum class lookup_status : std::uint8_t { ok, no_such_name, timed_out, canceled };
struct lookup_result {
  lookup_status code = lookup_status::ok;
  int address = 0;
};
lookup_status& outcome_of(lookup_result& answer) noexcept { return answer.code; }

// A result whose error says more than a code.
enum class bus_code : std::uint8_t { nack, canceled, timed_out };
struct bus_failure {
  bus_code code = bus_code::nack;
  int at_byte = 0;
};
bus_code& outcome_of(bus_failure& failure) noexcept { return failure.code; }

template <class R>
struct seen {
  bool done = false, threw = false;
  R result{};
};

template <class R>
task<void> limited(hand_time& time, hand_operation<R>& op, seen<R>& out) {
  out.result = co_await io::within(time, limit, [&](cancel_token stop) { return op.start(stop); });
  out.done = true;
}
template <class R>
task<void> limited(hand_time& time, hand_operation<R>& op, cancel_token stop, seen<R>& out) {
  out.result =
      co_await io::within(time, limit, stop, [&](cancel_token both) { return op.start(both); });
  out.done = true;
}

using number = io::outcome<int>;
number canceled() { return std::unexpected(io::error::canceled); }

} // namespace

TEST_CASE("within: a call that ends in time gives what it has, and the deadline goes") {
  hand_time time;
  hand_operation<number> op;
  seen<number> got;
  start_detached(limited(time, op, got));
  REQUIRE(time.armed.size() == 1);
  CHECK_EQ((time.armed[0]->at_ - time.now()).ns, limit.ns);
  time.advance(limit - time::duration{1});
  CHECK(!op.asked_to_stop);
  op.end(7);
  REQUIRE(got.done);
  REQUIRE(got.result.has_value());
  CHECK_EQ(*got.result, 7);
  CHECK_EQ(time.armed.size(), 0u);
}

TEST_CASE("within: at the limit the call is asked to stop, and its canceled is timed_out") {
  hand_time time;
  hand_operation<number> op;
  seen<number> got;
  start_detached(limited(time, op, got));
  time.advance(limit);
  CHECK(op.asked_to_stop);
  CHECK(!got.done); // it ends when the call has ended, not before
  op.end(canceled());
  REQUIRE(got.done);
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::timed_out);
}

TEST_CASE("within: a call that finished in spite of the limit gives its result or its error") {
  for (const number& ends : {number{7}, number{std::unexpected(io::error::connection_reset)}}) {
    hand_time time;
    hand_operation<number> op;
    seen<number> got;
    start_detached(limited(time, op, got));
    time.advance(limit);
    op.end(ends);
    REQUIRE(got.done);
    CHECK(got.result == ends);
  }
}

TEST_CASE("within: canceled stays canceled when neither the limit nor the program asked") {
  hand_time time;
  hand_operation<number> op;
  seen<number> got;
  start_detached(limited(time, op, got));
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::canceled);
}

TEST_CASE("within: the program's token ends the call, and its name is canceled") {
  hand_time time;
  hand_operation<number> op;
  cancel_source program;
  seen<number> got;
  start_detached(limited(time, op, program.token(), got));
  program.request_cancel();
  CHECK(op.asked_to_stop);
  time.advance(limit); // the limit comes too, but second
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::canceled);
}

TEST_CASE("within: a program that asks after the limit gets timed_out") {
  hand_time time;
  hand_operation<number> op;
  cancel_source program;
  seen<number> got;
  start_detached(limited(time, op, program.token(), got));
  time.advance(limit);
  program.request_cancel();
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::timed_out);
}

TEST_CASE("within: a token that was requested before the call reaches it at once") {
  hand_time time;
  hand_operation<number> op;
  cancel_source program;
  program.request_cancel();
  seen<number> got;
  start_detached(limited(time, op, program.token(), got));
  CHECK(op.asked_to_stop);
  time.advance(limit);
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::canceled);
}

TEST_CASE("within: a call that is ready at once does not suspend, with a limit of zero too") {
  hand_time time;
  hand_operation<number> op;
  op.ready = true;
  op.result = 9;
  seen<number> got;
  start_detached([](hand_time& t, hand_operation<number>& o, seen<number>& out) -> task<void> {
    out.result = co_await io::within(t, time::duration::zero(),
                                     [&](cancel_token stop) { return o.start(stop); });
    out.done = true;
  }(time, op, got));
  REQUIRE(got.done);
  CHECK(got.result == number{9});
}

TEST_CASE("within: a result with a code of its own is found through outcome_of") {
  hand_time time;
  hand_operation<lookup_result> op;
  seen<lookup_result> got;
  start_detached(limited(time, op, got));
  time.advance(limit);
  op.end({.code = lookup_status::canceled});
  REQUIRE(got.done);
  CHECK(got.result.code == lookup_status::timed_out);

  start_detached(limited(time, op, got));
  time.advance(limit);
  op.end({.code = lookup_status::ok, .address = 5});
  CHECK(got.result.code == lookup_status::ok);
  CHECK_EQ(got.result.address, 5);
}

TEST_CASE("within: a code inside an expected's error, and a completion's status, are found") {
  hand_time time;
  hand_operation<std::expected<int, bus_failure>> bus;
  seen<std::expected<int, bus_failure>> failed;
  start_detached(limited(time, bus, failed));
  time.advance(limit);
  bus.end(std::unexpected(bus_failure{.code = bus_code::canceled, .at_byte = 3}));
  REQUIRE(!failed.result);
  CHECK(failed.result.error().code == bus_code::timed_out);
  CHECK_EQ(failed.result.error().at_byte, 3);

  hand_operation<io::completion<std::size_t>> read;
  seen<io::completion<std::size_t>> ended;
  start_detached(limited(time, read, ended));
  time.advance(limit);
  read.end({std::unexpected(io::error::canceled), {}});
  REQUIRE(!ended.result.status);
  CHECK(ended.result.status.error() == io::error::timed_out);
}

TEST_CASE("within: a task is a call too, and what it throws passes through") {
  hand_time time;
  hand_operation<number> op;
  seen<number> got;
  const auto twice = [](hand_operation<number>& o, cancel_token stop) -> task<number> {
    const auto first = co_await o.start(stop);
    co_return first ? number{*first * 2} : first;
  };
  const auto run = [](hand_time& t, hand_operation<number>& o, auto call,
                      seen<number>& out) -> task<void> {
    try {
      out.result = co_await io::within(t, limit, [&](cancel_token stop) { return call(o, stop); });
    } catch (const std::runtime_error&) {
      out.threw = true;
    }
    out.done = true;
  };
  start_detached(run(time, op, twice, got));
  op.end(21);
  CHECK(got.result == number{42});

  start_detached(run(time, op, twice, got));
  time.advance(limit);
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::timed_out);

  op.fails = true;
  start_detached(run(time, op, twice, got));
  time.advance(limit);
  op.end(canceled());
  CHECK(got.threw);
  CHECK_EQ(time.armed.size(), 0u);
}

namespace {
// Takes a bool or an optional as it comes.
template <class R>
task<R> given(hand_operation<R>& op, cancel_token stop) {
  co_return co_await op.start(stop);
}
task<void> waits(hand_operation<int>& op, cancel_token stop) { (void)co_await op.start(stop); }
task<void> limited_void(hand_time& time, hand_operation<int>& op, seen<bool>& out,
                        cancel_token program = {}) {
  try {
    out.result = co_await io::within(time, limit, program,
                                     [&](cancel_token stop) { return waits(op, stop); });
  } catch (const std::runtime_error&) {
    out.threw = true;
  }
  out.done = true;
}
} // namespace

TEST_CASE("within: a bool and an optional come as the call gave them, at the limit too") {
  for (const bool says : {false, true}) {
    hand_time time;
    hand_operation<bool> valve;
    seen<bool> opened;
    start_detached([](hand_time& t, hand_operation<bool>& o, seen<bool>& out) -> task<void> {
      out.result = co_await io::within(t, limit, [&](cancel_token stop) { return given(o, stop); });
      out.done = true;
    }(time, valve, opened));
    time.advance(limit);
    CHECK(valve.asked_to_stop);
    CHECK(!opened.done);
    valve.end(says);
    REQUIRE(opened.done);
    CHECK_EQ(opened.result, says);

    using maybe = std::optional<int>;
    hand_operation<maybe> gauge;
    seen<maybe> level;
    start_detached(limited(time, gauge, level));
    time.advance(limit);
    gauge.end(says ? maybe(3) : maybe());
    REQUIRE(level.done);
    CHECK(level.result == (says ? maybe(3) : maybe()));
  }
}

TEST_CASE("within: a call that returns nothing gives whether it ended without being asked") {
  hand_time time;
  hand_operation<int> op;
  seen<bool> in_time;
  start_detached(limited_void(time, op, in_time));
  op.end(0);
  REQUIRE(in_time.done);
  CHECK(in_time.result);

  seen<bool> late;
  late.result = true;
  start_detached(limited_void(time, op, late));
  time.advance(limit);
  CHECK(!late.done);
  op.end(0);
  REQUIRE(late.done);
  CHECK(!late.result);

  cancel_source program;
  seen<bool> stopped;
  stopped.result = true;
  start_detached(limited_void(time, op, stopped, program.token()));
  program.request_cancel();
  op.end(0);
  REQUIRE(stopped.done);
  CHECK(!stopped.result);

  op.fails = true;
  seen<bool> failed;
  start_detached(limited_void(time, op, failed));
  op.end(0);
  CHECK(failed.threw);
}

TEST_CASE("no.hpp: which results are a no") {
  const auto answers = [](auto result) { return io::is_answer(result); };
  CHECK(answers(true));
  CHECK(!answers(false));
  CHECK(answers(std::optional<bool>(false))); // it holds an answer: false
  CHECK(!answers(std::optional<bool>()));
  CHECK(answers(number{0}));
  CHECK(!answers(number{std::unexpected(io::error::connection_reset)}));
  CHECK(!answers(canceled()));
  CHECK(answers(lookup_status::no_such_name)); // the server has answered
  CHECK(!answers(lookup_status::timed_out));
  CHECK(!answers(lookup_status::canceled));
  CHECK(answers(lookup_result{}));
  CHECK(!answers(lookup_result{.code = lookup_status::timed_out}));
  CHECK(!answers(io::completion<std::size_t>{std::unexpected(io::error::canceled), {}}));
  CHECK(answers(0));
  CHECK(io::can_say_no<bool>);
  CHECK(io::can_say_no<std::optional<int>>);
  CHECK(io::can_say_no<number>);
  CHECK(io::can_say_no<lookup_result>);
  CHECK(!io::can_say_no<int>);
}

TEST_CASE("within: a result that can only be moved is moved") {
  using box = std::expected<std::unique_ptr<int>, io::error>;
  hand_time time;
  hand_operation<box> op;
  seen<box> got;
  start_detached(limited(time, op, got));
  op.end(std::make_unique<int>(3));
  REQUIRE(got.result.has_value());
  CHECK_EQ(**got.result, 3);
}

TEST_CASE("within: a task destroyed while it waits leaves nothing armed or registered") {
  hand_time time;
  hand_operation<number> op;
  cancel_source program;
  seen<number> got;
  {
    auto waiting = limited(time, op, program.token(), got);
    waiting.handle().resume();
    REQUIRE(time.armed.size() == 1);
  }
  CHECK_EQ(time.armed.size(), 0u);
  program.request_cancel(); // nobody is registered with it any more
  CHECK(!op.asked_to_stop);
  CHECK(!got.done);
}

TEST_CASE("within: one inside another, and the limit that came first gives the name") {
  hand_time time;
  hand_operation<number> op;
  seen<number> got;
  start_detached([](hand_time& t, hand_operation<number>& o, seen<number>& out) -> task<void> {
    out.result = co_await io::within(t, limit, [&](cancel_token outer) {
      return io::within(t, limit * 2, outer, [&](cancel_token both) { return o.start(both); });
    });
    out.done = true;
  }(time, op, got));
  CHECK_EQ(time.armed.size(), 2u);
  time.advance(limit);
  CHECK(op.asked_to_stop);
  op.end(canceled());
  REQUIRE(!got.result);
  CHECK(got.result.error() == io::error::timed_out);
}
