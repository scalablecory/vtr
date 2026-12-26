// vtr::start_in: a task that goes with the variable it is in, given up from outside, by
// itself, by its handler, by another and by its owner's end, and the panic for one that
// waits for something that is no callback.
#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start_in.hpp>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// Answers in the order of the questions, and keeps those that were taken back, as a source
// that cannot forget.
struct source {
  std::vector<std::function<void()>> asked;
  int taken_back = 0;

  auto wait(bool fail = false) {
    return vtr::callback<int>([this, fail](auto done) {
      asked.emplace_back([done, fail] {
        if (fail)
          done.fail(vtr::connection_failure(vtr::errc::connection_refused));
        else
          done(1);
      });
      return [this]() noexcept { ++taken_back; };
    });
  }
  void answer(std::size_t which) {
    const auto call = asked.at(which);
    call();
  }
  void answer_all() {
    for (std::size_t i = 0; i < asked.size(); ++i)
      answer(i);
    asked.clear();
  }
};

// One in every coroutine of a test, so that `live` counts the bodies that have not gone.
struct local {
  int* live;
  explicit local(int& count) : live(&count) { ++count; }
  local(const local&) = delete;
  local& operator=(const local&) = delete;
  ~local() { --*live; }
};

void ignore(const std::exception&) {}

vtr::task<void> waits(source& from, int& live, std::string& log, char name, int times = 1) {
  const local here(live);
  for (int i = 0; i < times; ++i) {
    co_await from.wait();
    log += name;
  }
}

// A wait that is no callback: whoever has the handle resumes it.
struct by_hand {
  std::coroutine_handle<>* waiter;
  [[nodiscard]] bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) const noexcept { *waiter = h; }
  void await_resume() const noexcept {}
};
vtr::task<void> waits_by_hand(std::coroutine_handle<>& waiter) { co_await by_hand{&waiter}; }

bool names_the_limit(const std::pair<bool, std::string>& ended) {
  return ended.first &&
         ended.second.find("vtr::start_in: a task was given up while it waited "
                           "for something that is no vtr::callback") != std::string::npos;
}
template <class Body>
bool panics_by_name(Body&& body) {
  const auto [ended, said] = vtr::testing::panics_with(std::forward<Body>(body));
  return names_the_limit({ended, said});
}
} // namespace

TEST_CASE("start_in: a task runs at once, ends with its answer, and gives way to the next") {
  source from;
  int live = 0;
  std::string log;
  vtr::task<void> place;
  vtr::start_in(place, waits(from, live, log, 'a'), ignore);
  CHECK_EQ(live, 1);
  from.answer(0);
  CHECK_EQ(log, "a");
  CHECK_EQ(live, 0);
  CHECK(place.done());

  vtr::start_in(place, waits(from, live, log, 'b'), ignore);
  vtr::start_in(place, waits(from, live, log, 'c'), ignore);
  CHECK_EQ(live, 1);
  CHECK_EQ(from.taken_back, 1);
  from.answer(1); // for b, which has gone
  CHECK_EQ(log, "a");
  from.answer(2);
  CHECK_EQ(log, "ac");
  CHECK_EQ(live, 0);
  CHECK_EQ(from.taken_back, 1);
}

TEST_CASE("start_in: assigning to the variable gives up, and so does its end") {
  source from;
  int live = 0;
  std::string log;
  {
    vtr::task<void> place;
    vtr::start_in(place, waits(from, live, log, 'a'), ignore);
    place = {};
    CHECK_EQ(live, 0);
    CHECK_EQ(from.taken_back, 1);
    vtr::start_in(place, waits(from, live, log, 'b'), ignore);
  }
  CHECK_EQ(live, 0);
  CHECK_EQ(from.taken_back, 2);
  from.answer_all(); // after the owner
  CHECK_EQ(log, "");
}

TEST_CASE("start_in: a failure goes to the handler, before a wait and after one") {
  source from;
  vtr::task<void> place;
  int heard = 0;
  const auto hear = [&](const vtr::connection_failure& e) {
    heard += e.code() == vtr::errc::connection_refused ? 1 : 100;
  };
  vtr::start_in(
      place,
      []() -> vtr::task<void> {
        vtr::raise<vtr::connection_failure>(vtr::errc::connection_refused);
        co_return;
      }(),
      [&](const std::exception& e) { hear(dynamic_cast<const vtr::connection_failure&>(e)); });
  CHECK_EQ(heard, 1);
  vtr::start_in(
      place, [](source& s) -> vtr::task<void> { co_await s.wait(true); }(from),
      [&](const std::exception& e) { hear(dynamic_cast<const vtr::connection_failure&>(e)); });
  from.answer(0);
  CHECK_EQ(heard, 2);
}

TEST_CASE("start_in: a handler that throws ends the program, and so does a failure without one") {
  const auto fail = [](source& s) -> vtr::task<void> { co_await s.wait(true); };
  const auto [threw, ignored] = vtr::testing::panics_with([&] {
    source from;
    vtr::task<void> place;
    vtr::start_in(place, fail(from), [](const std::exception&) { throw 1; });
    from.answer(0);
  });
  CHECK(threw);
  const auto [ended, said] = vtr::testing::panics_with([&] {
    source from;
    vtr::task<void> place;
    vtr::start_in(place, fail(from));
    from.answer(0);
  });
  CHECK(ended);
  CHECK(said.find("connection_failure") != std::string::npos);
}

namespace {
// Pages that open others from everywhere.
struct pages {
  source* from;
  int* live;
  std::string log{};
  vtr::task<void> showing{};

  enum which { fails_at_once, opens_at_once, opens_later, child_fails, child_opens, last, twice };
  void open(which page) {
    vtr::start_in(showing, page == child_fails || page == child_opens ? joins(page) : body(page),
                  [this](const std::exception&) {
                    log += "failed ";
                    open(last);
                  });
  }
  vtr::task<void> body(which page) {
    const local here(*live);
    if (page == fails_at_once)
      vtr::raise<vtr::connection_failure>(vtr::errc::connection_refused);
    if (page == opens_at_once)
      open(last);
    co_await from->wait();
    if (page == opens_later || page == twice)
      open(last);
    if (page == twice)
      open(last);
    log += page == last ? "shown " : "on ";
    if (page == last)
      co_return;
    co_await from->wait();
    log += "never ";
  }
  vtr::task<int> part(which page) {
    const local here(*live);
    co_await from->wait();
    if (page == child_opens)
      open(last); // the other part still waits
    co_return co_await from->wait(page == child_fails);
  }
  vtr::task<void> joins(which page) {
    const local here(*live);
    const auto [a, b] = co_await vtr::when_all(part(page), part(last));
    log += "never " + std::to_string(a + b);
  }
};
std::string shown_after(pages::which page) {
  source from;
  int live = 0;
  pages p{&from, &live};
  p.open(page);
  from.answer_all();
  CHECK_EQ(live, 0);
  CHECK(p.showing.done());
  return p.log;
}
} // namespace

TEST_CASE("start_in: a task that opens the next goes on until its next wait, then it is gone") {
  CHECK_EQ(shown_after(pages::fails_at_once), "failed shown ");
  CHECK_EQ(shown_after(pages::opens_at_once), "shown ");
  CHECK_EQ(shown_after(pages::opens_later), "on shown ");
  CHECK_EQ(shown_after(pages::twice), "on shown ");
  CHECK_EQ(shown_after(pages::child_fails), "failed shown ");
  CHECK_EQ(shown_after(pages::child_opens), "shown ");
}

TEST_CASE("start_in: a task destroys its owner and goes on until its next wait") {
  source from;
  int live = 0;
  std::string log;
  auto owner = std::make_unique<vtr::task<void>>();
  const auto leaves = [](source& s, int& count, std::string& out,
                         std::unique_ptr<vtr::task<void>>& mine, bool wait) -> vtr::task<void> {
    const local here(count);
    co_await s.wait();
    mine.reset();
    out += "on";
    if (wait)
      co_await s.wait();
    out += "end";
  };
  vtr::start_in(*owner, leaves(from, live, log, owner, true), ignore);
  from.answer(0);
  CHECK_EQ(live, 0);
  CHECK_EQ(log, "on");
  from.answer(1);
  CHECK_EQ(log, "on");

  log.clear();
  owner = std::make_unique<vtr::task<void>>();
  vtr::start_in(*owner, leaves(from, live, log, owner, false), ignore);
  from.answer(2);
  CHECK_EQ(live, 0);
  CHECK_EQ(log, "onend");
}

TEST_CASE("start_in: a variable may move, while its task waits and from within it") {
  source from;
  int live = 0;
  std::string log;
  vtr::task<void> first, second;
  vtr::start_in(first, waits(from, live, log, 'a', 2), ignore);
  second = std::move(first);
  from.answer(0);
  CHECK_EQ(log, "a");
  second = {};
  CHECK_EQ(live, 0);

  vtr::start_in(
      first,
      [](source& s, int& count, vtr::task<void>& here, vtr::task<void>& there) -> vtr::task<void> {
        const local in(count);
        co_await s.wait();
        there = std::move(here);
        co_await s.wait();
        there = {};
        co_await s.wait();
      }(from, live, first, second),
      ignore);
  from.answer(2);
  CHECK_EQ(live, 1);
  CHECK(!first.valid());
  from.answer(3);
  CHECK_EQ(live, 0);
}

TEST_CASE("start_in: a handler starts a task in another variable") {
  source from;
  int live = 0;
  std::string log;
  vtr::task<void> one, other;
  vtr::start_in(
      one, [](source& s) -> vtr::task<void> { co_await s.wait(true); }(from),
      [&](const std::exception&) { vtr::start_in(other, waits(from, live, log, 'y'), ignore); });
  vtr::start_in(other, waits(from, live, log, 'x'), ignore);
  from.answer_all();
  CHECK_EQ(from.taken_back, 1);
  CHECK_EQ(log, "y");
  CHECK_EQ(live, 0);
}

TEST_CASE("start_in: two tasks give each other up, one within the other's answer") {
  source from;
  int live = 0;
  std::string log;
  vtr::task<void> one, other;
  // `one` answers `other` from within its own run, and `other` then gives up `one`.
  vtr::start_in(
      one,
      [](source& s, int& count, std::string& out, vtr::task<void>& it) -> vtr::task<void> {
        const local here(count);
        co_await s.wait();
        s.answer(1);
        out += "1";
        it = {};
        co_await s.wait();
        out += "never";
      }(from, live, log, other),
      ignore);
  vtr::start_in(
      other,
      [](source& s, int& count, std::string& out, vtr::task<void>& it) -> vtr::task<void> {
        const local here(count);
        co_await s.wait();
        it = {};
        out += "2";
        co_await s.wait();
        out += "never";
      }(from, live, log, one),
      ignore);
  from.answer(0);
  CHECK_EQ(log, "21");
  CHECK_EQ(live, 0);
}

TEST_CASE("start_in: what goes with a task answers another of its own waits") {
  source from;
  int live = 0;
  std::string log;
  struct answers {
    source* s;
    explicit answers(source& of) : s(&of) {}
    answers(const answers&) = delete;
    answers& operator=(const answers&) = delete;
    ~answers() { s->answer(0); }
  };
  const auto part = [](source& s, bool last) -> vtr::task<void> {
    std::optional<answers> at_end;
    if (last)
      at_end.emplace(s);
    co_await s.wait();
  };
  vtr::task<void> place;
  vtr::start_in(
      place,
      [](auto p, source& s, int& count, std::string& out) -> vtr::task<void> {
        const local here(count);
        co_await vtr::when_all(p(s, false), p(s, true));
        out += "never";
      }(part, from, live, log),
      ignore);
  place = {};
  CHECK_EQ(live, 0);
  CHECK_EQ(log, "");
}

TEST_CASE("start_in: what goes with the old task starts another in the variable") {
  source from;
  int live = 0;
  std::string log;
  vtr::task<void> place;
  struct starts {
    std::function<void()> start;
    explicit starts(std::function<void()> f) : start(std::move(f)) {}
    starts(const starts&) = delete;
    starts& operator=(const starts&) = delete;
    ~starts() { start(); }
  };
  vtr::start_in(
      place,
      [](source& s, std::function<void()> then) -> vtr::task<void> {
        const starts at_end(std::move(then));
        co_await s.wait();
      }(from, [&] { vtr::start_in(place, waits(from, live, log, 'z'), ignore); }),
      ignore);
  vtr::start_in(place, waits(from, live, log, 'n'), ignore); // given up before it began
  from.answer_all();
  CHECK_EQ(log, "z");
  CHECK_EQ(live, 0);
}

TEST_CASE("start_in: joins within joins are given up, whichever part has ended") {
  const auto pair = [](source& s) -> vtr::task<void> {
    const auto one = [](source& from) -> vtr::task<void> { co_await from.wait(); };
    co_await vtr::when_all(one(s), one(s), one(s));
  };
  for (std::size_t answered = 0; answered <= 7; ++answered) {
    source from;
    int live = 0;
    vtr::task<void> place;
    vtr::start_in(
        place,
        [](auto p, source& s, int& count) -> vtr::task<void> {
          const local here(count);
          co_await vtr::when_all(p(s), p(s));
          co_await s.wait();
        }(pair, from, live),
        ignore);
    for (std::size_t i = 0; i < answered; ++i)
      from.answer(i);
    CHECK_EQ(live, answered == 7 ? 0 : 1);
    place = {};
    CHECK_EQ(live, 0);
  }
}

TEST_CASE("start_in: a task that waits for no callback runs to its end, but is not given up") {
  std::coroutine_handle<> waiter;
  vtr::task<void> place;
  vtr::start_in(place, waits_by_hand(waiter), ignore);
  waiter.resume();
  CHECK(place.done());
  place = {};

  CHECK(panics_by_name([] {
    std::coroutine_handle<> h;
    vtr::task<void> one;
    vtr::start_in(one, waits_by_hand(h), ignore);
    one = {};
  }));
  CHECK(panics_by_name([] { // beside a callback, in either order
    std::coroutine_handle<> h;
    source from;
    vtr::task<void> one;
    vtr::start_in(
        one,
        [](source& s, std::coroutine_handle<>& w) -> vtr::task<void> {
          const auto asks = [](source& of) -> vtr::task<void> { co_await of.wait(); };
          co_await vtr::when_all(asks(s), waits_by_hand(w), asks(s));
        }(from, h),
        ignore);
    one = {};
  }));
  CHECK(panics_by_name([] { // gives itself up, resumed by something else
    std::coroutine_handle<> h;
    vtr::task<void> one;
    vtr::start_in(
        one,
        [](std::coroutine_handle<>& w, vtr::task<void>& mine) -> vtr::task<void> {
          co_await by_hand{&w};
          mine = {};
        }(h, one),
        ignore);
    h.resume();
  }));
  CHECK(panics_by_name([] { // gives itself up after a callback, then waits for something else
    std::coroutine_handle<> h;
    source from;
    vtr::task<void> one;
    vtr::start_in(
        one,
        [](source& s, std::coroutine_handle<>& w, vtr::task<void>& mine) -> vtr::task<void> {
          co_await s.wait();
          mine = {};
          co_await by_hand{&w};
        }(from, h, one),
        ignore);
    from.answer(0);
  }));
}

TEST_CASE("start_in: a callback begun and not awaited does not stand for the wait") {
  CHECK(panics_by_name([] {
    std::coroutine_handle<> h;
    source from;
    vtr::task<void> one;
    vtr::start_in(
        one,
        [](source& s, std::coroutine_handle<>& w) -> vtr::task<void> {
          auto begun = s.wait();
          co_await by_hand{&w};
          co_await begun;
        }(from, h),
        ignore);
    one = {};
  }));
}

TEST_CASE("start_in: given up on another thread, it panics by name") {
  CHECK(panics_by_name([] {
    source from;
    int live = 0;
    std::string log;
    vtr::task<void> one;
    vtr::start_in(one, waits(from, live, log, 'a'), ignore);
    std::thread([&] { one = {}; }).join();
  }));
}

TEST_CASE("start_in: an owner that outlives the thread's list of waits still gives up") {
  static int live = 0;
  static int undone = 0;
  std::thread([] {
    // Made before the list, so it goes after it, as an object with static lifetime does.
    thread_local vtr::task<void> showing;
    showing = {};
    const auto many = []() -> vtr::task<void> {
      const local here(live);
      co_await vtr::callback<int>([](auto) { return []() noexcept { ++undone; }; });
    };
    vtr::start_in(showing, many(), ignore);
    CHECK_EQ(live, 1);
  }).join();
  CHECK_EQ(live, 0);
  CHECK_EQ(undone, 1);
}

TEST_CASE("start_in: objects with static lifetime give their tasks up when the program ends") {
  const auto end = vtr::testing::run_in_child(
      [](void*) {
        // More than the table's first row holds. The table goes with the thread, so first.
        static std::array<vtr::task<void>, 40> pages;
        const auto show = []() -> vtr::task<void> {
          co_await vtr::callback<int>(
              [](auto) { return []() noexcept { std::fputs("taken back\n", stderr); }; });
        };
        for (vtr::task<void>& page : pages)
          vtr::start_in(page, show(), ignore);
        std::exit(7);
      },
      nullptr, true);
  CHECK(end.how == vtr::testing::child_end::kind::exited);
  CHECK_EQ(end.code, 7);
  std::size_t taken_back = 0;
  for (std::size_t at = 0; (at = end.text.find("taken back", at)) != std::string::npos; ++at)
    ++taken_back;
  CHECK_EQ(taken_back, 40u);
}

TEST_CASE("start_in: refused a frame, it throws, and what was in the variable stays") {
  // The task's frame, the one around it and the holder's: the first is refused in the call that
  // makes the task.
  for (std::size_t n = 1; n <= 4; ++n) {
    source from;
    int live = 0;
    std::string log;
    vtr::task<void> place;
    vtr::start_in(place, waits(from, live, log, 'o'), ignore);
    from.asked.reserve(4);
    log.reserve(8);
    bool threw = false;
    {
      const vtr::refused_frames::refuse_nth refusal(n);
      try {
        vtr::start_in(place, waits(from, live, log, 'n'), ignore);
      } catch (const vtr::out_of_space&) {
        threw = true;
      }
    }
    CHECK_EQ(threw, n <= 3);
    CHECK_EQ(live, 1);
    from.answer_all();
    CHECK_EQ(log, n <= 3 ? "o" : "n");
    CHECK_EQ(live, 0);
  }
}
