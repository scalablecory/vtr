// sync::mailbox and sync::workers on each thing that a loop sleeps in: an exec::program, this
// system's ring or port, its network, a network that a test makes up, and a simulated world.
#include "thread_fixtures.hpp"

#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/program.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/sim/doorbell.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/sync/workers.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#ifdef _WIN32
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iocp/port.hpp>
#else
#include <vtr/uring/doorbell.hpp>
#include <vtr/uring/ring.hpp>
#endif

using namespace vtr;

namespace {

// What came of values, a failure, an answer, a limit and an end.
struct seen {
  int sum = 0;
  int answer = 0;
  std::string threw;
  bool limited = false;
  bool off_the_loop = false;
};

template <class... Here>
task<void> with_threads(seen& out, exec::executor& loop, Here&... here) {
  const auto home = std::this_thread::get_id();
  sync::workers crew(here...);
  out.answer = co_await crew.run([] { return 42; });
  out.off_the_loop = co_await crew.run([] { return std::this_thread::get_id(); }) != home;
  const auto late = co_await io::within(loop, time::milliseconds(10), [&](io::cancel_token stop) {
    return crew.run_with_copies(stop, sync::testing::nap, 60);
  });
  out.limited = !late.has_value();
  sync::mailbox<int, 4> box(here...);
  box.start([](auto& to) {
    for (int i = 1; i <= 1'000; ++i)
      CHECK(to.send(i));
    throw std::runtime_error("unplugged");
  });
  try {
    while (const auto got = co_await box.receive())
      out.sum += *got;
  } catch (const std::runtime_error& failure) {
    out.threw = failure.what();
  }
  box.start([](auto& to) { // the box goes while this one is at it
    while (to.send(1)) {
    }
  });
  (void)co_await box.receive();
}
void check(const seen& saw) {
  CHECK_EQ(saw.answer, 42);
  CHECK(saw.off_the_loop);
  CHECK(saw.limited);
  CHECK_EQ(saw.sum, 1'000 * 1'001 / 2);
  CHECK_EQ(saw.threw, "unplugged");
}

} // namespace

TEST_CASE("sync machines: a program without a network") {
  seen saw;
  exec::run([&](exec::program& here) { return with_threads(saw, here.loop(), here); });
  check(saw);
}

TEST_CASE("sync machines: this system's ring or port") {
  seen saw;
#ifdef _WIN32
  iocp::port machine;
#else
  uring::ring machine;
  REQUIRE(machine.init().has_value());
#endif
  exec::run(machine, [&](exec::executor& ex) { return with_threads(saw, ex, ex, machine); });
  check(saw);
}

TEST_CASE("sync machines: this system's network") {
  seen saw;
  net::run([&](net::system_network& net) { return with_threads(saw, net.loop(), net); });
  check(saw);
}

namespace {

// The same calls in a simulation: jobs run on the loop, in no time, and a task sends.
template <class... Here>
task<void> without_threads(seen& out, exec::executor& loop, Here&... here) {
  const auto home = std::this_thread::get_id();
  const time::instant began = loop.now();
  sync::workers crew(here..., 4);
  out.answer = co_await crew.run([] { return 42; });
  out.off_the_loop = co_await crew.run([] { return std::this_thread::get_id(); }) != home;
  const auto copied = co_await io::within(loop, time::seconds(1), [&](io::cancel_token stop) {
    return crew.run_with_copies(stop, [](int by) { return 2 * by; }, 21);
  });
  CHECK_EQ(copied.value_or(0), 42);
  CHECK(loop.now() == began);
  sync::mailbox<int, 4> box(here...);
  loop.spawn([](exec::executor& on, auto to) -> task<void> {
    for (int i = 1; i <= 10; ++i) {
      co_await on.sleep_for(time::seconds(60));
      CHECK(to.try_send(i) == sync::send_outcome::sent);
    }
  }(loop, box.make_sender()));
  while (const auto got = co_await box.receive())
    out.sum += *got;
  CHECK(loop.now() - began == time::seconds(600));
}
void check_simulated(const seen& saw) {
  CHECK_EQ(saw.answer, 42);
  CHECK(!saw.off_the_loop);
  CHECK_EQ(saw.sum, 55);
}
task<void> nobody_sends(exec::executor& ex, sim::world& alone) {
  sync::mailbox<int> box(ex, alone);
  const auto out = box.make_sender();
  (void)co_await box.receive();
}
task<void> starts_a_thread(exec::executor& ex, sim::world& alone) {
  sync::mailbox<int> box(ex, alone);
  box.start([](auto&) {});
  co_return;
}

} // namespace

TEST_CASE("sync machines: a network that a test makes up") {
  seen saw;
  net::testing::made_up_network net;
  net::run(net, [&](auto& same) { return without_threads(saw, same.loop(), same); });
  check_simulated(saw);
}

TEST_CASE("sync machines: a simulated doorbell that rang before the wait is heard") {
  sim::world world;
  int heard = 0;
  exec::run(world, [&](exec::executor&) {
    return [](sim::world& on, int& count) -> task<void> {
      auto bell = doorbell_for(on);
      bell.ring();
      bell.ring();
      count += co_await bell.wait();
      bell.ring();
      count += co_await bell.wait();
    }(world, heard);
  });
  CHECK_EQ(heard, 2);
}

TEST_CASE("sync machines: a simulated world, where a box that nobody fills is a stall") {
  seen saw;
  sim::world world;
  exec::run(world, [&](exec::executor& ex) { return without_threads(saw, ex, ex, world); });
  check_simulated(saw);
  const auto stalls = testing::panics_with([] {
    sim::world alone;
    exec::run(alone, [&](exec::executor& ex) { return nobody_sends(ex, alone); });
  });
  CHECK(stalls.first);
  const auto starts = testing::panics_with([] {
    sim::world alone;
    exec::run(alone, [&](exec::executor& ex) { return starts_a_thread(ex, alone); });
  });
  CHECK(starts.first);
  CHECK(starts.second.find("a simulation has no threads") != std::string::npos);
}
