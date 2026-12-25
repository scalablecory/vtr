// The product page when a service is down, when nothing catches the failure, and when an
// answer never comes.
#include "event_loop.hpp"

#include <coroutine>
#include <cstdio>
#include <exception>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

vtr::task<int> price(event_loop& loop) { co_return co_await question{loop, 10, fails}; }
vtr::task<int> stock(event_loop& loop) { co_return co_await question{loop, 20, 4}; }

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

// A service that takes the callback and loses it.
vtr::task<void> forgotten_page() {
  co_await std::suspend_always{};
  std::puts("an answer after all");
}

// guide: hook
struct page_hook : vtr::detached_hook {
  bool finished = false;
  page_hook() {
    on_done = [](detached_hook* self) noexcept { static_cast<page_hook*>(self)->finished = true; };
    on_failure = [](detached_hook*, std::exception_ptr failure) noexcept {
      try {
        std::rethrow_exception(std::move(failure));
      } catch (const std::exception& e) {
        std::printf("a page failed: %s\n", e.what());
      } catch (...) { // nothing may leave this function
        std::puts("a page failed");
      }
    };
  }
};
// guide: end

// guide: run
void run(const char* name, event_loop& loop, vtr::task<void> page) {
  page_hook hook;
  const std::coroutine_handle<> running = vtr::make_detached(std::move(page), &hook);
  if (!running) {
    std::printf("%s: no memory to start it\n", name);
    return;
  }
  running.resume(); // to its first wait; start_detached does these two in one
  loop.run();
  std::printf("%s: %s\n", name, hook.finished ? "over" : "still waiting, given up");
  if (!hook.finished)
    running.destroy(); // nobody will call it back: the loop has nothing left
}
// guide: end

} // namespace

int main() {
  event_loop loop;
  run("show_page", loop, show_page(loop));
  run("careless_page", loop, careless_page(loop));
  run("forgotten_page", loop, forgotten_page());
}
