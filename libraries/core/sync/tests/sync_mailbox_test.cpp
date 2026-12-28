// sync::mailbox with real threads (mailbox.hpp): what is sent arrives, and each end at each
// moment. The schedules of the block that they share are in sync_mail_model_test.cpp.
#include "thread_fixtures.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/program.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using sync::testing::comes;
using sync::testing::heard_lines;
using sync::testing::nap;

TEST_CASE("sync mailbox: what a thread sends arrives, all and in order, and then the end") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int, 4> box(here);
    box.start([](auto& out) {
      for (int i = 0; i < 20'000; ++i)
        CHECK(out.send(i));
    });
    int next = 0;
    while (const auto got = co_await box.receive())
      CHECK_EQ(*got, next++);
    CHECK_EQ(next, 20'000);
  });
}

TEST_CASE("sync mailbox: each of several senders keeps its order, and the end is the last one's") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<std::pair<int, int>, 8> box(here);
    for (int who = 0; who < 3; ++who)
      box.start([who](auto& out) {
        for (int i = 0; i < 5'000; ++i)
          CHECK(out.send({who, i}));
      });
    int next[3]{};
    while (const auto got = co_await box.receive())
      CHECK_EQ(got->second, next[got->first]++);
    for (const int count : next)
      CHECK_EQ(count, 5'000);
  });
}

TEST_CASE("sync mailbox: what a thread throws comes out in its place, and the others go on") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    std::atomic<bool> first_threw{false};
    box.start([](auto& out) {
      CHECK(out.send(1));
      throw std::runtime_error("A unplugged");
    });
    CHECK_EQ(co_await box.receive(), std::optional(1));
    std::string threw;
    try {
      (void)co_await box.receive();
    } catch (const std::runtime_error& failure) {
      threw = failure.what();
    }
    CHECK_EQ(threw, "A unplugged");
    first_threw = true;
    box.start([](auto& out) {
      for (int i = 2; i < 5; ++i)
        CHECK(out.send(i));
      throw std::runtime_error("B unplugged");
    });
    for (int i = 2; i < 5; ++i)
      CHECK_EQ(co_await box.receive(), std::optional(i));
    try {
      (void)co_await box.receive();
    } catch (const std::runtime_error& failure) {
      threw = failure.what();
    }
    CHECK_EQ(threw, "B unplugged");
    CHECK(!co_await box.receive());
  });
}

TEST_CASE("sync mailbox: two threads that throw at once are both heard") {
  for (int round = 0; round < 200; ++round)
    exec::run([](exec::program& here) -> task<void> {
      sync::mailbox<int> box(here);
      for (const int who : {1, 10})
        box.start([who](auto& out) {
          CHECK(out.send(who));
          throw who;
        });
      int values = 0;
      int thrown = 0;
      for (bool more = true; more;) {
        try {
          const auto got = co_await box.receive();
          more = got.has_value();
          values += got.value_or(0);
        } catch (const int who) {
          thrown += who;
          CHECK(values % (2 * who) >= who); // what it had sent came before
        }
      }
      CHECK_EQ(values, 11);
      CHECK_EQ(thrown, 11);
    });
}

TEST_CASE("sync mailbox: a failure keeps its place when a later one comes before its turn") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    box.start([](auto& out) {
      CHECK(out.send(1) && out.send(2));
      throw std::runtime_error("first");
    });
    std::string log;
    const auto next = [](sync::mailbox<int>& from, std::string& into) -> task<void> {
      try {
        into += std::to_string((co_await from.receive()).value_or(0)) + " ";
      } catch (const std::runtime_error& failure) {
        into += std::string(failure.what()) + " ";
      }
    };
    nap(20); // it has thrown, and its failure is seen beside its first value
    co_await next(box, log);
    box.start([](auto& out) {
      CHECK(out.send(3));
      throw std::runtime_error("second");
    });
    nap(20);
    for (int i = 0; i < 4; ++i)
      co_await next(box, log);
    CHECK_EQ(log, "1 2 first 3 second ");
  });
}

TEST_CASE("sync mailbox: a failure that nobody received is told when the box goes") {
  const heard_lines heard(time::seconds(30));
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    box.start([](auto& out) {
      CHECK(out.send(1));
      throw std::runtime_error("the cable is out");
    });
    CHECK_EQ(co_await box.receive(), std::optional(1));
  });
  CHECK(heard_lines::has("sync_mailbox_test.cpp:"));
  CHECK(heard_lines::has("threw \"the cable is out\", and nobody received it"));
}

namespace {
task<void> leave_it_full(exec::program& here, std::atomic<bool>& refused) {
  std::atomic<bool> tries{false};
  sync::mailbox<int, 2> box(here);
  box.start([&](auto& out) {
    int i = 0;
    while (out.send(i++))
      tries = i > 1;
    CHECK(out.closed());
    CHECK(out.try_send(1) == sync::send_outcome::closed);
    refused = true;
  });
  CHECK_EQ(co_await box.receive(), std::optional(0));
  CHECK(comes(tries));
  nap(5);
}
} // namespace

TEST_CASE("sync mailbox: a thread that waits for room is let go when the box goes") {
  std::atomic<bool> refused{false};
  exec::run([&](exec::program& here) { return leave_it_full(here, refused); });
  CHECK(refused.load());
}

TEST_CASE("sync mailbox: a thread that waits for room in another box is let go too") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int, 2> kept(here); // nobody reads it
    std::atomic<bool> fills{false};
    std::atomic<bool> ended{false};
    {
      sync::mailbox<int, 2> box(here);
      box.start([&, other = kept.make_sender()](auto&) {
        CHECK(other.send(1));
        CHECK(other.send(2));
        fills = true;
        CHECK(!other.send(3));
        CHECK(!other.closed());
        ended = true;
      });
      CHECK(comes(fills));
      nap(5);
    }
    CHECK(ended.load());
    co_return;
  });
}

TEST_CASE("sync mailbox: a stop ends the wait, and leaves what is in the box for the next") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    std::optional out(box.make_sender());
    io::cancel_source stop;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      scope.start([](auto& from, io::cancel_token asked) -> task<void> {
        CHECK(!co_await from.receive(asked));
      }(box, stop.token()));
      stop.request_cancel();
    });
    CHECK(out->try_send(7) == sync::send_outcome::sent);
    out.reset();
    CHECK(!co_await box.receive(stop.token())); // a sender that never rests cannot hold it up
    CHECK_EQ(co_await box.receive(), std::optional(7));
  });
}

TEST_CASE("sync mailbox: a stop after the value came is too late, and the value is given") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    auto out = box.make_sender();
    io::cancel_source stop;
    std::optional<int> got;
    const auto one = [](auto& from, io::cancel_token asked, auto& into) -> task<void> {
      into = co_await from.receive(asked);
    }(box, stop.token(), got);
    one.handle().resume();
    CHECK(out.try_send(8) == sync::send_outcome::sent);
    here.poll(); // it is woken, and has not run
    CHECK(!one.done());
    stop.request_cancel();
    co_await here.loop().sleep_for(time::milliseconds(1));
    CHECK(one.done());
    CHECK_EQ(got, std::optional(8));
  });
}

TEST_CASE("sync mailbox: a task that is destroyed while it receives loses no value") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    auto out = box.make_sender();
    const auto waits = [](auto& from) -> task<void> { (void)co_await from.receive(); };
    {
      const task<void> one = waits(box);
      one.handle().resume();
    }
    CHECK(out.try_send(1) == sync::send_outcome::sent);
    {
      const task<void> two = waits(box); // finds the value at once, and has it
      two.handle().resume();
      CHECK(two.done());
    }
    {
      const task<void> three = waits(box);
      three.handle().resume();
      CHECK(out.try_send(2) == sync::send_outcome::sent);
      here.poll(); // it is woken, and has not run
    }
    CHECK_EQ(co_await box.receive(), std::optional(2));
  });
}

TEST_CASE("sync mailbox: a value is taken from the caller only when it was sent") {
  exec::run([](exec::program& here) -> task<void> {
    auto box = std::make_unique<sync::mailbox<std::unique_ptr<int>, 2>>(here);
    auto out = box->make_sender();
    auto value = std::make_unique<int>(5);
    CHECK(out.try_send(std::make_unique<int>(1)) == sync::send_outcome::sent);
    CHECK(out.try_send(std::make_unique<int>(2)) == sync::send_outcome::sent);
    CHECK(out.try_send(value) == sync::send_outcome::full);
    CHECK(value != nullptr);
    box.reset();
    CHECK(out.try_send(value) == sync::send_outcome::closed);
    CHECK(!out.send(value));
    CHECK(value != nullptr);
    co_return;
  });
}

namespace {
// Counts on which thread it goes.
struct leftover {
  std::thread::id home = std::this_thread::get_id();
  std::atomic<int>* elsewhere;
  explicit leftover(std::atomic<int>& count) : elsewhere(&count) {}
  leftover(leftover&& from) noexcept
      : home(from.home), elsewhere(std::exchange(from.elsewhere, nullptr)) {}
  leftover& operator=(leftover&&) = delete;
  ~leftover() {
    if (elsewhere != nullptr && std::this_thread::get_id() != home)
      ++*elsewhere;
  }
};
task<void> leave_one_in_it(exec::program& here, std::atomic<int>& elsewhere, std::thread& other) {
  sync::mailbox<leftover> box(here);
  CHECK(box.make_sender().try_send(leftover(elsewhere)) == sync::send_outcome::sent);
  other = std::thread([out = box.make_sender()] {
    while (!out.closed())
      nap(1);
  });
  co_return;
}
} // namespace

TEST_CASE("sync mailbox: what nobody received goes on the loop's thread, also under a sender") {
  std::atomic<int> elsewhere{0};
  std::thread other;
  exec::run([&](exec::program& here) { return leave_one_in_it(here, elsewhere, other); });
  other.join();
  CHECK_EQ(elsewhere.load(), 0);
}

TEST_CASE("sync mailbox: a sender that was moved out of its work goes on after a throw") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    std::thread driver;
    box.start([&](auto& out) {
      driver = std::thread([mine = std::move(out)] {
        nap(5);
        CHECK(mine.send(5));
      });
      throw std::runtime_error("no such device");
    });
    bool threw = false;
    try {
      (void)co_await box.receive();
    } catch (const std::runtime_error&) {
      threw = true;
    }
    CHECK(threw);
    CHECK_EQ(co_await box.receive(), std::optional(5));
    CHECK(!co_await box.receive());
    driver.join();
  });
}

TEST_CASE("sync mailbox: an end that waits long says so once, with the place of the box") {
  const heard_lines heard(time::milliseconds(20));
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    for (int i = 0; i < 2; ++i)
      box.start([](auto&) { nap(120); });
    co_return;
  });
  const std::string& lines = heard_lines::lines();
  CHECK(lines.starts_with("vtr: the end of sync::mailbox ("));
  CHECK(heard_lines::has("sync_mailbox_test.cpp:"));
  CHECK_EQ(lines.find('\n'), lines.size() - 1);
}

TEST_CASE("sync mailbox: threads that are over go before the box does") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    int sum = 0;
    for (int i = 0; i < 300; ++i) {
      box.start([i](auto& out) { CHECK(out.send(i)); });
      sum += (co_await box.receive()).value_or(-1);
    }
    CHECK_EQ(sum, 299 * 300 / 2);
  });
}

TEST_CASE("sync mailbox: what would wait for ever panics and says why") {
  using testing::panics_with;
  const auto has = [](const std::pair<bool, std::string>& end, const char* text) {
    return end.first && end.second.find(text) != std::string::npos;
  };
  CHECK(has(panics_with([] {
              exec::run([](exec::program& here) -> task<void> {
                sync::mailbox<int> box(here);
                (void)co_await box.receive(); // nobody ever had a sender
              });
            }),
            "every task waits for something that cannot come"));
  CHECK(has(panics_with([] {
              exec::run([](exec::program& here) -> task<void> {
                sync::mailbox<int, 2> box(here);
                const auto out = box.make_sender();
                for (int i = 0; i < 3; ++i)
                  (void)out.send(i);
                co_return;
              });
            }),
            "sender::send waits for the loop that it runs on"));
  CHECK(has(panics_with([] {
              exec::run([](exec::program& here) -> task<void> {
                sync::mailbox<int> box(here);
                std::thread([&box] { (void)box.make_sender(); }).join();
                co_return;
              });
            }),
            "make the sender before the thread begins"));
  CHECK(has(panics_with([] {
              exec::run([](exec::program& here) -> task<void> {
                sync::mailbox<int> box(here);
                auto out = box.make_sender();
                const auto mine = std::move(out);
                (void)out.try_send(1); // NOLINT(bugprone-use-after-move)
                co_return;
              });
            }),
            "this sender was moved away"));
}

TEST_CASE("sync mailbox: a program ends when the last sender does, wherever the loop is") {
  // The last sender goes while nobody receives: whoever sleeps for good then must hear of it.
  for (int round = 0; round < 50; ++round) {
    const auto end = testing::panics_with([] {
      exec::run([](exec::program& here) -> task<void> {
        sync::mailbox<int> box(here);
        box.start([](auto&) { nap(1); });
        sync::mailbox<int> other(here);
        (void)co_await other.receive();
      });
    });
    CHECK(end.first);
  }
}
