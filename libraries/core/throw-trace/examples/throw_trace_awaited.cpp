// The bakery on the web. Each price comes later, and then the event loop goes on with the
// task that waits for it.
#include <coroutine>
#include <cstdio>
#include <string>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/throw_trace/print.hpp>

std::coroutine_handle<> waiting; // stands in for your event loop: whom to go on with

struct later {
  bool await_ready() { return false; }
  void await_suspend(std::coroutine_handle<> task) { waiting = task; }
  void await_resume() {}
};

// guide: tasks
vtr::task<double> price_of(std::string item) {
  co_await later{}; // until the price list has answered
  co_return std::stod(item == "bread" ? "3.20" : "free");
}

vtr::task<double> bill() {
  const double bread = co_await price_of("bread");
  const double water = co_await price_of("water");
  co_return bread + water;
}

vtr::task<void> order_page() {
  try {
    const double sum = co_await bill();
    std::printf("%.2f euros\n", sum);
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
// guide: end

int main() {
  if (!vtr::start_detached(order_page()))
    return 1;
  while (waiting)
    std::exchange(waiting, nullptr).resume();
}
