// The event loop and the question of coro_example.cpp, for the other examples. A question
// here may also fail, or never be answered.
#pragma once

#include <coroutine>
#include <functional>
#include <map>
#include <utility>
#include <vtr/core/failure.hpp>

struct event_loop {
  int now = 0; // milliseconds
  std::multimap<int, std::function<void()>> due;

  void call_after(int milliseconds, std::function<void()> callback) {
    due.emplace(now + milliseconds, std::move(callback));
  }
  void run() {
    while (!due.empty()) {
      const auto next = due.extract(due.begin());
      now = next.key();
      next.mapped()();
    }
  }
};

inline constexpr int fails = -1; // an answer: the service is down

struct question {
  event_loop& loop;
  int milliseconds, answer;

  bool await_ready() { return false; }
  void await_suspend(std::coroutine_handle<> waiting) { loop.call_after(milliseconds, waiting); }
  // guide: failing
  int await_resume() {
    if (answer == fails)
      vtr::raise<vtr::connection_failure>(vtr::errc::connection_refused);
    return answer;
  }
  // guide: end
};
