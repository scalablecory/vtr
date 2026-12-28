// sync::workers with real threads (workers.hpp): the answer and the failure of a job come
// back, and a stop, a task that is destroyed and the end of the crew at each moment.
#include "thread_fixtures.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/exec/program.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/sync/workers.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sync::testing::comes;
using sync::testing::heard_lines;
using sync::testing::nap;

TEST_CASE("sync workers: a job runs on another thread, and its answer comes back") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    const auto home = std::this_thread::get_id();
    const auto there = co_await crew.run([] { return std::this_thread::get_id(); });
    CHECK(there != home);
    CHECK(std::this_thread::get_id() == home);
    int seen = 0;
    co_await crew.run([&] { seen = 5; }); // the variables of the task that waits
    CHECK_EQ(seen, 5);
    const auto moved = co_await crew.run([] { return std::make_unique<int>(7); });
    CHECK_EQ(*moved, 7);
  });
}

TEST_CASE("sync workers: what a job throws is thrown where it is awaited") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    std::string threw;
    try {
      co_await crew.run([] { throw std::runtime_error("no paper"); });
    } catch (const std::runtime_error& failure) {
      threw = failure.what();
    }
    CHECK_EQ(threw, "no paper");
    CHECK_EQ(co_await crew.run([] { return 1; }), 1);
  });
}

TEST_CASE("sync workers: one thread takes the jobs in order, and four take four at once") {
  exec::run([](exec::program& here) -> task<void> {
    for (const int threads : {1, 4}) {
      sync::workers crew(here, threads);
      std::vector<int> order;
      std::atomic<int> inside{0};
      std::atomic<bool> all{false};
      co_await exec::with_scope([&](exec::open_scope& scope) {
        for (int i = 0; i < 4; ++i)
          scope.start(
              [](auto& on, auto& log, auto& now, auto& full, int id, int wanted) -> task<void> {
                co_await on.run([&] {
                  if (++now == wanted)
                    full = true;
                  CHECK(comes(full));
                  if (wanted == 1) {
                    log.push_back(id);
                    --now;
                  }
                });
              }(crew, order, inside, all, i, threads));
      });
      if (threads == 1)
        CHECK((order == std::vector{0, 1, 2, 3}));
      else
        CHECK_EQ(inside.load(), 4);
    }
  });
}

TEST_CASE("sync workers: a crew of nobody has one thread") {
  exec::run([](exec::program& here) -> task<void> {
    for (const int threads : {0, -3}) {
      sync::workers crew(here, threads);
      CHECK_EQ(co_await crew.run([] { return 4; }), 4);
    }
  });
}

namespace {
template <class Answer, class Work>
task<void> keep(sync::workers& crew, io::cancel_token stop, Work work,
                std::optional<Answer>& into) {
  into.emplace(co_await crew.run(stop, std::move(work)));
}
} // namespace

TEST_CASE("sync workers: a stop takes a job out of the line, and one that runs may look") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    io::cancel_source stop;
    std::atomic<bool> begun{false};
    std::atomic<bool> second{false};
    std::optional<io::result<int>> runs;
    std::optional<io::result<void>> waits;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(keep(
          crew, stop.token(),
          [&](sync::stop_asked stopped) {
            begun = true;
            while (!stopped)
              nap(1);
            return 3;
          },
          runs));
      scope.start(keep(crew, stop.token(), [&] { second = true; }, waits));
      CHECK(comes(begun));
      stop.request_cancel();
    });
    CHECK_EQ(**runs, 3); // it had begun, and its answer counts
    CHECK(!waits->has_value() && waits->error() == io::error::canceled);
    CHECK(!second.load());
    const auto late = co_await crew.run(stop.token(), [] { return 1; });
    CHECK(!late.has_value());
    // The next job is not asked to stop because the last one was.
    CHECK(!co_await crew.run([](sync::stop_asked stopped) { return static_cast<bool>(stopped); }));
  });
}

TEST_CASE("sync workers: a job that gives an io::result is not wrapped in another") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    io::cancel_source stop;
    const auto answer = co_await crew.run(
        stop.token(), []() -> io::result<int> { return std::unexpected(io::error::timed_out); });
    static_assert(std::is_same_v<decltype(answer), const io::result<int>>);
    CHECK(!answer.has_value() && answer.error() == io::error::timed_out);
  });
}

TEST_CASE("sync workers: a job that waits in send is let go when it is to stop") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    sync::mailbox<int, 2> progress(here); // outlives the scope, and nobody empties it
    io::cancel_source stop;
    std::atomic<bool> full{false};
    std::optional<io::result<int>> sent;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(keep(
          crew, stop.token(),
          [&, out = progress.make_sender()] {
            int count = 0;
            while (out.send(count)) {
              ++count;
              full = count == 2;
            }
            return count;
          },
          sent));
      CHECK(comes(full));
      nap(5);
      stop.request_cancel();
    });
    CHECK_EQ(**sent, 2);
  });
}

namespace {
task<void> fills(sync::workers& crew, sync::mailbox<int, 2>::sender out, io::cancel_token stop) {
  (void)co_await crew.run(stop, [&] {
    for (int i = 0; out.send(i); ++i) {
    }
  });
}
task<void> throws(exec::executor& on) {
  co_await on.sleep_for(time::milliseconds(5));
  throw std::runtime_error("the display is unplugged");
}
} // namespace

TEST_CASE("sync workers: a task that throws beside a job that waits in send does not hang") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    sync::mailbox<int, 2> progress(here);
    std::string threw;
    try {
      co_await exec::with_scope([&](exec::open_scope& scope) {
        scope.start(fills(crew, progress.make_sender(), scope.token()));
        scope.start(throws(here.loop()));
      });
    } catch (const std::runtime_error& failure) {
      threw = failure.what();
    }
    CHECK_EQ(threw, "the display is unplugged");
  });
}

namespace {
constexpr const char* waits_for_room = "run(scope.token(), work)";
int times_said() {
  int count = 0;
  for (auto at = heard_lines::lines().find(waits_for_room); at != std::string::npos;
       at = heard_lines::lines().find(waits_for_room, at + 1))
    ++count;
  return count;
}
// Three values into a box that holds two, with a stop or with none.
task<void> sends_three(sync::workers& crew, sync::mailbox<int, 2>::sender out,
                       std::optional<io::cancel_token> stop) {
  const auto work = [&] {
    for (int i = 0; i < 3 && out.send(i); ++i) {
    }
  };
  if (stop)
    (void)co_await crew.run(*stop, work);
  else
    co_await crew.run(work);
}
// Receives nothing for a while, and then all; `said` lines have come until then.
task<void> receives_late(exec::executor& on, sync::mailbox<int, 2>& progress, int said) {
  co_await on.sleep_for(time::milliseconds(100));
  CHECK_EQ(times_said(), said);
  while (co_await progress.receive()) {
  }
}
task<void> one_late_round(exec::program& here, sync::workers& crew,
                          std::optional<io::cancel_token> stop, int said) {
  sync::mailbox<int, 2> progress(here);
  co_await exec::with_scope([&](exec::open_scope& scope) {
    scope.start(sends_three(crew, progress.make_sender(), stop));
    scope.start(receives_late(here.loop(), progress, said));
  });
}
task<void> sends_many(sync::workers& crew, sync::mailbox<int, 2>::sender out) {
  co_await crew.run([&] {
    for (int i = 0; i < 60 && out.send(i); ++i) {
    }
  });
}
// The box is full all the time, and it moves.
task<void> takes_its_time(exec::executor& on, sync::mailbox<int, 2>& progress, int& taken) {
  while (co_await progress.receive()) {
    ++taken;
    co_await on.sleep_for(time::milliseconds(10));
  }
}
} // namespace

TEST_CASE("sync workers: a job that waits long for room, and cannot be stopped, says why") {
  const heard_lines heard(time::milliseconds(20));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    io::cancel_source stop;
    co_await one_late_round(here, crew, stop.token(), 0);
    co_await one_late_round(here, crew, std::nullopt, 1);
    CHECK(heard_lines::has("sync_workers_test.cpp:"));          // the place of the box
    co_await one_late_round(here, crew, io::cancel_token(), 2); // nobody can stop this one
  });
}

TEST_CASE("sync workers: a job that finds room in time says nothing") {
  const heard_lines heard(time::milliseconds(400));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    sync::mailbox<int, 2> progress(here);
    int count = 0;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(sends_many(crew, progress.make_sender()));
      scope.start(takes_its_time(here.loop(), progress, count));
    });
    CHECK_EQ(count, 60);
  });
  CHECK_EQ(times_said(), 0);
}

namespace {
// The first job, which nothing can stop, has waited for room when all that it sends is taken.
// Then one with a stop waits in the same box for longer than an end is patient.
task<void> a_second_job_waits(exec::program& here, sync::workers& crew,
                              sync::mailbox<int, 2>& progress, exec::open_scope& scope,
                              io::cancel_token stop, bool heard_of_the_first) {
  if (heard_of_the_first)
    co_await here.loop().sleep_for(time::milliseconds(30));
  else
    nap(30); // the loop finds room and the ring of the first at once
  for (int i = 0; i < 3; ++i)
    CHECK_EQ(co_await progress.receive(), std::optional(i));
  scope.start(sends_three(crew, progress.make_sender(), stop));
  co_await here.loop().sleep_for(time::milliseconds(250));
  CHECK_EQ(times_said(), 0);
  while (co_await progress.receive()) {
  }
}
// The loop is held up until the line is due, and makes room before it hears anything.
task<void> receives_after_a_break(exec::executor& on, sync::mailbox<int, 2>& progress) {
  co_await on.sleep_for(time::milliseconds(30));
  nap(120);
  for (int i = 0; i < 3; ++i)
    CHECK_EQ(co_await progress.receive(), std::optional(i));
  CHECK_EQ(times_said(), 0);
}
// Waits for room twice, each time for longer than an end is patient.
task<void> takes_one_late(exec::executor& on, sync::mailbox<int, 2>& progress) {
  co_await on.sleep_for(time::milliseconds(100));
  CHECK_EQ(co_await progress.receive(), std::optional(0));
  co_await receives_late(on, progress, 1);
}
} // namespace

TEST_CASE("sync workers: the line about a full box is only for a job that still waits") {
  const heard_lines heard(time::milliseconds(100));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    io::cancel_source stop;
    for (const bool heard_of_the_first : {true, false}) {
      sync::mailbox<int, 2> progress(here);
      co_await exec::with_scope([&](exec::open_scope& scope) {
        scope.start(sends_three(crew, progress.make_sender(), std::nullopt));
        scope.start(
            a_second_job_waits(here, crew, progress, scope, stop.token(), heard_of_the_first));
      });
    }
  });
}

TEST_CASE("sync workers: a loop that is held up and then makes room says nothing of a full box") {
  const heard_lines heard(time::milliseconds(100));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    sync::mailbox<int, 2> progress(here);
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(sends_three(crew, progress.make_sender(), std::nullopt));
      scope.start(receives_after_a_break(here.loop(), progress));
    });
  });
}

TEST_CASE("sync workers: the line about a full box comes once for each box") {
  const heard_lines heard(time::milliseconds(20));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    sync::mailbox<int, 2> progress(here);
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start(sends_many(crew, progress.make_sender()));
      scope.start(takes_one_late(here.loop(), progress));
    });
  });
  CHECK_EQ(times_said(), 1);
}

namespace {
// Tells when it is destroyed, and where.
struct tracked {
  std::thread::id* last;
  std::atomic<int>* gone;
  tracked(std::thread::id& where, std::atomic<int>& count) : last(&where), gone(&count) {}
  tracked(tracked&& from) noexcept : last(from.last), gone(std::exchange(from.gone, nullptr)) {}
  tracked(const tracked&) = delete;
  tracked& operator=(tracked&&) = delete;
  ~tracked() {
    if (gone != nullptr) {
      *last = std::this_thread::get_id();
      ++*gone;
    }
  }
};
std::atomic<bool> let_go{false};
int ask_late(int question) {
  (void)comes(let_go);
  return question + 1;
}
// Its job throws when nobody waits for it any more; `loop_runs` afterwards, or ends at once.
task<void> leave_one_behind(exec::program& here, bool loop_runs, tracked argument,
                            const std::atomic<int>& gone) {
  let_go = false;
  sync::workers crew(here);
  const auto late =
      co_await io::within(here.loop(), time::milliseconds(10), [&](io::cancel_token stop) {
        return crew.run_with_copies(
            stop,
            [](sync::stop_asked stopped, const tracked&) {
              while (!stopped)
                nap(1);
              (void)comes(let_go);
              throw std::runtime_error("nobody wants it");
            },
            std::move(argument));
      });
  CHECK(!late.has_value());
  let_go = true;
  if (loop_runs) {
    CHECK_EQ(co_await crew.run([] { return 1; }), 1); // after it, on the same thread
    CHECK_EQ(gone.load(), 1);
  }
}
} // namespace

TEST_CASE("sync workers: a time limit ends the wait for a job that owns what it uses") {
  let_go = false;
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    const auto late =
        co_await io::within(here.loop(), time::milliseconds(20), [&](io::cancel_token stop) {
          return crew.run_with_copies(stop, ask_late, 41);
        });
    CHECK(!late.has_value());
    CHECK(!let_go.load()); // the job still runs
    let_go = true;
    const auto answer =
        co_await io::within(here.loop(), time::seconds(10), [&](io::cancel_token stop) {
          return crew.run_with_copies(stop, ask_late, 41);
        });
    CHECK_EQ(answer.value_or(0), 42);
  });
}

TEST_CASE("sync workers: a job that was left behind is dropped on the loop, whatever it threw") {
  const auto home = std::this_thread::get_id();
  for (const bool loop_runs : {true, false}) {
    std::thread::id where;
    std::atomic<int> gone{0};
    exec::run([&](exec::program& here) {
      return leave_one_behind(here, loop_runs, tracked(where, gone), gone);
    });
    CHECK_EQ(gone.load(), 1);
    CHECK(where == home);
  }
}

TEST_CASE("sync workers: a stop at every moment gives an answer or canceled, and frees all") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    std::thread::id where;
    std::atomic<int> gone{0};
    int ended = 0;
    constexpr int rounds = 2'000;
    for (int i = 0; i < rounds; ++i) {
      io::cancel_source stop;
      const auto one = [](auto& on, auto token, auto argument, int& count) -> task<void> {
        const auto answer = co_await on.run_with_copies(
            token, [](const tracked&) { return 1; }, std::move(argument));
        count += !answer || *answer == 1;
      };
      co_await exec::with_scope([&](exec::open_scope& scope) {
        scope.start(one(crew, stop.token(), tracked(where, gone), ended));
        scope.start(one(crew, stop.token(), tracked(where, gone), ended));
        sync::testing::spin(i % 400 * 10);
        stop.request_cancel();
      });
    }
    CHECK_EQ(ended, 2 * rounds);
    co_await crew.run([] {}); // those that were left behind are over
    CHECK_EQ(gone.load(), 2 * rounds);
  });
}

TEST_CASE("sync workers: a stop after the answer came is too late, and the answer is given") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    io::cancel_source stop;
    std::optional<io::result<int>> got;
    const auto one = [](auto& on, io::cancel_token asked, auto& into) -> task<void> {
      into.emplace(co_await on.run_with_copies(asked, [] { return 5; }));
    }(crew, stop.token(), got);
    one.handle().resume();
    for (int i = 0; i < 2'000 && !here.poll(); ++i)
      nap(1); // then it is woken, and has not run
    CHECK(!one.done());
    stop.request_cancel();
    co_await here.loop().sleep_for(time::milliseconds(1));
    CHECK(one.done());
    CHECK_EQ(got->value_or(0), 5);
  });
}

TEST_CASE("sync workers: a task that is destroyed takes its job along, at every moment") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here, 2);
    std::thread::id where;
    std::atomic<int> gone{0};
    for (int i = 0; i < 500; ++i) {
      int mine = 0; // the job writes here: it must be over when the task is
      const auto one = [](auto& on, int& into) -> task<void> {
        co_await on.run([&] { into = 1; });
      };
      const auto two = [](auto& on, auto argument) -> task<void> {
        (void)co_await on.run_with_copies({}, [](const tracked&) {}, std::move(argument));
      };
      const task<void> plain = one(crew, mine);
      const task<void> copies = two(crew, tracked(where, gone));
      plain.handle().resume();
      copies.handle().resume();
      sync::testing::spin(i % 100 * 25);
      if (i % 2 == 0)
        co_await here.loop().yield();
      if (i % 3 == 0)
        here.poll(); // posted, and not run
    }
  });
}

TEST_CASE("sync workers: a loop that stands still for a job says so") {
  const heard_lines heard(time::milliseconds(20));
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    {
      const task<void> one = [](auto& on) -> task<void> {
        co_await on.run([] { nap(100); });
      }(crew);
      one.handle().resume();
      nap(5);
    }
    CHECK(heard_lines::has("the end of a task whose job runs in sync::workers ("));
    CHECK(heard_lines::has("sync_workers_test.cpp:"));
    const auto left =
        co_await io::within(here.loop(), time::milliseconds(5), [&](io::cancel_token stop) {
          return crew.run_with_copies(stop, nap, 150);
        });
    CHECK(!left.has_value());
  });
  CHECK(heard_lines::has("vtr: the end of sync::workers ("));
}

TEST_CASE("sync workers: a crew within a job has a loop of its own") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    const int answer = co_await crew.run([] {
      return exec::run([](exec::program& inner) -> task<int> {
        sync::workers more(inner, 2);
        co_return co_await more.run([] { return 7; });
      });
    });
    CHECK_EQ(answer, 7);
  });
}

TEST_CASE("sync workers: a crew that goes while a task waits for it panics") {
  const auto end = testing::panics_with([] {
    exec::run([](exec::program& here) -> task<void> {
      auto crew = std::make_unique<sync::workers>(here);
      const task<void> one = [](auto& on) -> task<void> { co_await on.run([] {}); }(*crew);
      one.handle().resume();
      crew.reset();
      co_return;
    });
  });
  CHECK(end.first);
  CHECK(end.second.find("sync::workers is destroyed while a task waits") != std::string::npos);
}
