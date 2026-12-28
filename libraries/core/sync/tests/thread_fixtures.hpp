// What the tests of mailbox.hpp and workers.hpp share.
#pragma once

#include <atomic>
#include <chrono>
#include <coroutine>
#include <string>
#include <thread>
#include <vtr/exec/program.hpp>
#include <vtr/sync/detail/threads.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sync::testing {

inline void nap(int milliseconds) {
  std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

// A little while, for a race to fall otherwise each time.
inline void spin(int steps) {
  std::atomic<int> count{0};
  while (count.fetch_add(1, std::memory_order_relaxed) < steps) {
  }
}

// Waits for another thread to say something, for ten seconds at most: true when it did.
inline bool comes(const std::atomic<bool>& said) {
  for (int i = 0; i < 10'000 && !said; ++i)
    nap(1);
  return said;
}

// Keeps the lines of an end that waits and of a failure that nobody received, for as long as
// it lives; an end waits `patience` before it says so.
class heard_lines {
public:
  explicit heard_lines(time::duration patience) : before_(detail::when_standing_still()) {
    lines().clear();
    detail::when_standing_still() = {patience, [](const char* line) noexcept { lines() += line; }};
  }
  heard_lines(const heard_lines&) = delete;
  heard_lines& operator=(const heard_lines&) = delete;
  ~heard_lines() { detail::when_standing_still() = before_; }

  static std::string& lines() {
    static std::string all;
    return all;
  }
  static bool has(const char* text) { return lines().find(text) != std::string::npos; }

private:
  detail::standing_still before_;
};

} // namespace vtr::sync::testing
