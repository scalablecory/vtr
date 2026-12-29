// A basket, whose number of products is known only when the program runs: all prices are asked
// for at once.
#include "event_loop.hpp"

#include <cstdio>
#include <exception>
#include <utility>
#include <vector>
#include <vtr/coro/callback.hpp>
#include <vtr/coro/start.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all_range.hpp>

namespace {

// The later a product was put into the shop, the sooner its price is there.
vtr::task<int> price(event_loop& loop, int product) {
  co_return co_await ask(loop, 40 - 10 * product, 100 * product);
}

// guide: basket
vtr::task<void> show_basket(event_loop& loop, std::vector<int> products) {
  std::vector<vtr::task<int>> asked;
  for (const int product : products)
    asked.push_back(price(loop, product));
  const std::vector<int> cents = co_await vtr::when_all(std::move(asked));

  for (std::size_t i = 0; i < products.size(); ++i)
    std::printf("%d ms: product %d costs %d cents\n", loop.now, products[i], cents[i]);
}
// guide: end

void report(const std::exception& e) { std::printf("no basket: %s\n", e.what()); }

} // namespace

int main() {
  event_loop loop;
  vtr::start(show_basket(loop, {1, 3, 2}), report);
  loop.run();
}
