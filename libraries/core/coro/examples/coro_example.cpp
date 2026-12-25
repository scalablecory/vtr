// A shop's product page. It needs the price and the stock, which are asked for at the same
// time, and then the delivery time, which depends on the stock.
#include <cstdio>
#include <functional>
#include <map>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

// Stands in for your event loop: calls each callback when its time has come.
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

// A question to a service, made to work with co_await. The service calls back after some
// milliseconds, and the callback is the waiting coroutine itself.
struct question {
  event_loop& loop;
  int milliseconds, answer;

  bool await_ready() { return false; } // the answer is not there yet, so wait
  void await_suspend(std::coroutine_handle<> waiting) { loop.call_after(milliseconds, waiting); }
  int await_resume() { return answer; } // what co_await gives
};

vtr::task<int> price(event_loop& loop) { co_return co_await question{loop, 30, 1299}; }
vtr::task<int> stock(event_loop& loop) { co_return co_await question{loop, 20, 4}; }

vtr::task<void> show_page(event_loop& loop) {
  const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));
  std::printf("%d ms: %d.%02d euros, %d in stock\n", loop.now, cents / 100, cents % 100, pieces);

  const int days = co_await question{loop, 15, pieces > 0 ? 2 : 14};
  std::printf("%d ms: with you in %d days\n", loop.now, days);
}

int main() {
  event_loop loop;
  if (!vtr::start_detached(show_page(loop))) // runs until the page first has to wait
    return 1;
  std::printf("%d ms: the page waits, the program goes on\n", loop.now);
  loop.run();
}
