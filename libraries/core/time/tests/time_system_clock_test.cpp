// time::system_clock against the standard library's own clock.
#include <chrono>
#include <vtr/testing/testing.hpp>
#include <vtr/time/system_clock.hpp>

using namespace vtr;

namespace {
std::int64_t steady_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
} // namespace

TEST_CASE("time: the system's clock tells steady_clock's time, in nanoseconds") {
  const time::system_clock clock;
  for (int i = 0; i < 100; ++i) {
    const std::int64_t before = steady_ns();
    const std::int64_t now = clock.now().ns;
    const std::int64_t after = steady_ns();
    CHECK(before <= now);
    CHECK(now <= after);
  }
}

TEST_CASE("time: the system's clock sleeps until a moment, and not for one that has passed") {
  const time::system_clock clock;
  const time::instant start = clock.now();
  time::system_clock::sleep_until(start + 20_ms);
  CHECK(clock.now() >= start + 20_ms);

  const time::instant again = clock.now();
  time::system_clock::sleep_until(again - 1_h);
  time::system_clock::sleep_until(time::instant::min());
  CHECK(clock.now() - again < 10_s); // either would be an hour, or for ever
}
