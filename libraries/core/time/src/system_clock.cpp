// In a source of its own: <chrono> and <thread> would cost every includer seconds.
#include <chrono>
#include <thread>
#include <vtr/time/system_clock.hpp>

namespace vtr::time {

namespace {
// In pieces of a day, so that no standard library adds a far time to its own clock and
// overflows.
constexpr duration longest_sleep = hours(24);
} // namespace

instant system_clock::now() const noexcept {
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  return {std::chrono::duration_cast<std::chrono::nanoseconds>(since).count()};
}

void system_clock::sleep_until(instant when) noexcept {
  for (;;) {
    const duration left = when - system_clock().now();
    if (left <= duration::zero())
      return;
    std::this_thread::sleep_for(
        std::chrono::nanoseconds((left < longest_sleep ? left : longest_sleep).ns));
  }
}

} // namespace vtr::time
