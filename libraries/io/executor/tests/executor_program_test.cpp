// exec::program (program.hpp): the loop that another thread wakes. Its sleep under a model is
// in executor_program_model_test.cpp.
#include <atomic>
#include <string>
#include <thread>
#include <vtr/exec/program.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

TEST_CASE("executor program: another thread wakes the loop, and a ring before the wait counts") {
  const int answer = exec::run([](exec::program& here) -> task<int> {
    std::atomic<int> heard{0};
    auto bell = doorbell_for(here);
    bell.ring();
    co_await bell.wait();
    heard = 1;
    std::thread other([&] {
      while (heard != 1)
        std::this_thread::yield();
      bell.ring();
    });
    co_await bell.wait();
    other.join();
    co_return 7;
  });
  CHECK_EQ(answer, 7);
}

TEST_CASE("executor program: a doorbell wakes the loop from a timer's sleep, long before it") {
  exec::run([](exec::program& here) -> task<void> {
    const time::instant began = here.now();
    io::cancel_source late;
    const exec::executor::deadline limit(here.loop(), late, began + time::seconds(20));
    auto bell = doorbell_for(here);
    std::thread other([&] {
      std::this_thread::yield();
      bell.ring();
    });
    co_await bell.wait();
    other.join();
    CHECK(here.now() - began < time::seconds(10));
  });
}

TEST_CASE("executor program: timers go on") {
  exec::run([](exec::program& here) -> task<void> {
    const time::instant began = here.now();
    co_await here.loop().sleep_for(time::milliseconds(5));
    CHECK(here.now() - began >= time::milliseconds(5));
  });
}

TEST_CASE("executor program: when nobody can ring and every task waits, it says so") {
  const auto alone = testing::panics_with([] {
    exec::run([](exec::program& here) -> task<void> {
      auto bell = doorbell_for(here);
      bell.rung_by(nullptr, [](void*) noexcept { return false; });
      co_await bell.wait();
    });
  });
  CHECK(alone.first);
  CHECK(alone.second.find("every task waits for something that cannot come") != std::string::npos);
}
