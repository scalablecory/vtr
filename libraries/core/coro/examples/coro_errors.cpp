// The product page when a service is down, when nothing catches the failure, and when an
// answer never comes.
#include "event_loop.hpp"

#include <coroutine>
#include <cstdio>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

vtr::task<int> price(event_loop& loop) { co_return co_await ask(loop, 10, fails); }
vtr::task<int> stock(event_loop& loop) { co_return co_await ask(loop, 20, 4); }

// guide: catch
vtr::task<void> show_page(event_loop& loop) {
  try {
    const auto [cents, pieces] = co_await vtr::when_all(price(loop), stock(loop));
    std::printf("%d ms: %d cents, %d in stock\n", loop.now, cents, pieces);
  } catch (const vtr::connection_failure& e) {
    std::printf("%d ms: nothing to show now: %s\n", loop.now, e.what());
  }
}
// guide: end

vtr::task<void> careless_page(event_loop& loop) {
  const int cents = co_await price(loop);
  std::printf("%d cents\n", cents);
}

void report(const std::exception& e) { std::printf("a page failed: %s\n", e.what()); }

// guide: forgotten
// Asks a service that never calls back.
vtr::task<void> forgotten_page() {
  co_await vtr::callback(
      [](auto /*done*/) { return []() noexcept { std::puts("the question is taken back"); }; });
  std::puts("an answer after all");
}
// guide: end

} // namespace

int main() {
  event_loop loop;
  vtr::start(show_page(loop), report);
  loop.run();
  // guide: careless
  vtr::start(careless_page(loop), report);
  loop.run();
  // guide: end

  // guide: give-up
  const std::coroutine_handle<> page = vtr::make_detached(forgotten_page());
  if (!page) // no memory to start it
    return 1;
  page.resume(); // to its first wait
  loop.run();    // the loop has nothing left, and the page has not finished
  page.destroy();
  // guide: end
}
