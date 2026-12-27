// Two programs whose tasks are given up: a shop whose customer goes on before the page is
// there, and a lamp that gets another order while it fades.
#include "event_loop.hpp"

#include <cstdio>
#include <exception>
#include <optional>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>

namespace {

vtr::task<int> price(event_loop& loop, int product) {
  co_return co_await ask(loop, 10, product == 3 ? fails : product * 100);
}
vtr::task<int> stock(event_loop& loop, int product) {
  co_return co_await ask(loop, 20, product == 4 ? 0 : product);
}

// guide: page
class shop_window {
public:
  explicit shop_window(event_loop& loop) : loop_(&loop) {}
  shop_window(const shop_window&) = delete; // the task uses this object where it is
  shop_window& operator=(const shop_window&) = delete;

  // The customer's click. The page that was there goes, loaded or not.
  void open(int product) {
    showing_ = browse(product);
    showing_.handle().resume(); // runs until it first has to wait
  }

private:
  // Shows one page after the other, until one stays.
  vtr::task<void> browse(std::optional<int> product) {
    while (product) {
      bool failed = false;
      try {
        product = co_await show(*product);
      } catch (const std::exception& e) {
        std::printf("%d ms: no product %d: %s\n", loop_->now, *product, e.what());
        failed = true;
      }
      if (failed) {
        co_await vtr::callback([this](auto done) { loop_->call_after(1000, done); });
        product = 1; // the home page
      }
    }
  }

  // Returns the product to show next, if there is one.
  vtr::task<std::optional<int>> show(int product) {
    const auto [cents, pieces] =
        co_await vtr::when_all(price(*loop_, product), stock(*loop_, product));
    if (pieces == 0)
      co_return product + 1; // its successor
    std::printf("%d ms: product %d: %d cents, %d in stock\n", loop_->now, product, cents, pieces);
    co_return std::nullopt;
  }

  event_loop* loop_;
  vtr::task<void> showing_; // the last member, so the first to go: the task uses the others
};
// guide: end

// guide: lamp
class lamp {
public:
  explicit lamp(event_loop& loop) : loop_(&loop) {}
  lamp(const lamp&) = delete;
  lamp& operator=(const lamp&) = delete;

  void fade_to(int level) {
    fading_ = fade(level);
    fading_.handle().resume();
  }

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
  shop_window window(loop);
  window.open(7);
  window.open(2); // 7 is given up
  loop.run();
  window.open(4); // sold out, and sends the customer on to 5
  loop.run();
  window.open(3); // fails, and after a while the home page is there
  loop.run();

  lamp bedside(loop);
  bedside.fade_to(3);
  loop.call_after(7, [&] { bedside.fade_to(0); });
  loop.run();
  // guide: end
}
