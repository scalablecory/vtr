// A shop's product page. It asks for the price and the stock at the same time, and then for
// the delivery time, which depends on the stock.
#include <cstdio>
#include <functional>
#include <map>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start.hpp>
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

// A question to a service, which calls back with the answer.
vtr::task<int> ask(event_loop& loop, int milliseconds, int answer) {
  co_return co_await vtr::callback<int>(
      [&](auto done) { loop.call_after(milliseconds, [done, answer] { done(answer); }); });
}

vtr::task<void> show_page(event_loop& loop) {
  const auto [cents, pieces] = co_await vtr::when_all(ask(loop, 30, 1299), ask(loop, 20, 4));
  std::printf("%d ms: %d.%02d euros, %d in stock\n", loop.now, cents / 100, cents % 100, pieces);

  const int days = co_await ask(loop, 15, pieces > 0 ? 2 : 14);
  std::printf("%d ms: with you in %d days\n", loop.now, days);
}

int main() {
  event_loop loop;
  vtr::start(show_page(loop), // runs until the page first has to wait
             [](const std::exception& e) { std::printf("no page: %s\n", e.what()); });
  std::printf("%d ms: the page waits, the program goes on\n", loop.now);
  loop.run();
}
