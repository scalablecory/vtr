// A test of a page: runs it with answers of the test's own choosing, on a clock that is only a
// number.
#include "event_loop.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

vtr::task<void> ask(question service, int& answer) { answer = co_await service; }

// guide: page
// The code under test: when the customer can have it, or 0 when nobody knows.
vtr::task<void> delivery(event_loop& loop, question price, question stock, int& days) {
  int cents = 0, pieces = 0;
  try {
    co_await vtr::when_all(ask(price, cents), ask(stock, pieces));
    days = co_await question{loop, 15, pieces > 0 ? 2 : 14};
  } catch (const vtr::connection_failure&) {
    days = 0;
  }
}

void check(const char* name, int pieces) {
  event_loop loop;
  int days = -1;
  const bool started =
      vtr::start_detached(delivery(loop, {loop, 30, 1299}, {loop, 20, pieces}, days));
  loop.run();
  std::printf("%-10s %2d days, after %d ms%s\n", name, days, loop.now, started ? "" : "?");
}
// guide: end

} // namespace

int main() {
  // guide: cases
  check("in stock:", 4);
  check("sold out:", 0);
  check("no answer:", fails);
  // guide: end
}
