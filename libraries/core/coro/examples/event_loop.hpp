// The event loop of coro_example.cpp and a question to a service, for the other examples. A
// question here may also fail.
#pragma once

#include <functional>
#include <map>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/callback.hpp>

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

// guide: failing
// No coroutine, so it has no frame: write `co_await ask(...)`.
inline auto ask(event_loop& loop, int milliseconds, int answer) {
  return vtr::callback<int>([&](auto done) {
    loop.call_after(milliseconds, [done, answer] {
      if (answer == fails)
        done.fail(vtr::connection_failure(vtr::errc::connection_refused));
      else
        done(answer);
    });
  });
}
// guide: end
