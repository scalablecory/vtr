// Two programs whose tasks are given up: a page that the customer leaves before it is there,
// and a lamp that gets another order while it fades.
#include "event_loop.hpp"

#include <cstdio>
#include <exception>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start_in.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

vtr::task<int> price(event_loop& loop, int product) {
  co_return co_await ask(loop, 10, product == 3 ? fails : product * 100);
}
vtr::task<int> stock(event_loop& loop, int product) { co_return co_await ask(loop, 20, product); }

// guide: page
class product_page {
public:
  explicit product_page(event_loop& loop) : loop_(&loop) {}

  void open(int product) {
    vtr::start_in(showing_, show(product), [this](const std::exception&) { open(1); });
  }

private:
  vtr::task<void> show(int product) {
    const auto [cents, pieces] =
        co_await vtr::when_all(price(*loop_, product), stock(*loop_, product));
    std::printf("%d ms: product %d: %d cents, %d in stock\n", loop_->now, product, cents, pieces);
  }

  event_loop* loop_;
  vtr::task<void> showing_; // the last member: the task uses the others
};
// guide: end

// guide: lamp
class lamp {
public:
  explicit lamp(event_loop& loop) : loop_(&loop) {}

  void fade_to(int level) { vtr::start_in(fading_, fade(level)); }

private:
  vtr::task<void> fade(int level) {
    while (level_ != level) {
      level_ += level_ < level ? 1 : -1;
      std::printf("%d ms: level %d\n", loop_->now, level_);
      co_await vtr::callback([this](auto done) { loop_->call_after(5, done); });
    }
  }

  event_loop* loop_;
  int level_ = 0;
  vtr::task<void> fading_;
};
// guide: end

} // namespace

int main() {
  event_loop loop;
  // guide: use
  product_page page(loop);
  page.open(7);
  page.open(2); // 7 is given up
  loop.run();
  page.open(3); // fails, and its handler opens 1
  loop.run();

  {
    lamp bedside(loop);
    bedside.fade_to(3);
    loop.call_after(7, [&] { bedside.fade_to(0); });
    loop.call_after(12, [&] { bedside.fade_to(9); });
    loop.call_after(14, [&] { loop.due.clear(); }); // the evening is over
    loop.run();
  } // the lamp goes while it fades
  // guide: end
}
