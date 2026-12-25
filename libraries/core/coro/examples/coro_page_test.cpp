// A test of a page: runs it with answers of the test's own choosing, on a clock that is only a
// number.
#include "event_loop.hpp"

#include <cstdio>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

// guide: page
struct service {
  int milliseconds, answer; // when it answers, and what
};
vtr::task<int> answer_of(event_loop& loop, service one) {
  co_return co_await ask(loop, one.milliseconds, one.answer);
}

// The code under test: when the customer can have it, or 0 when nobody knows.
vtr::task<void> delivery(event_loop& loop, service price, service stock, int& days) {
  try {
    const auto [cents, pieces] =
        co_await vtr::when_all(answer_of(loop, price), answer_of(loop, stock));
    days = co_await ask(loop, 15, pieces > 0 ? 2 : 14);
  } catch (const vtr::connection_failure&) {
    days = 0;
  }
}

void check(const char* name, int pieces) {
  event_loop loop;
  int days = -1;
  vtr::start(delivery(loop, {30, 1299}, {20, pieces}, days));
  loop.run();
  std::printf("%-10s %2d days, after %d ms\n", name, days, loop.now);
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
