// The memory goes at some moment of the evening and comes back three seconds later.
#include "pizza.hpp"

#include <vtr/sim/buffers.hpp>
#include <vtr/sim/search.hpp>

struct kitchen {
  int empty = 0; // orders with nothing in them
  void take(std::string_view order) { empty += order.empty(); }
};

// guide: memory
void evening_without_memory(sim::test_bench& bench) {
  bench.network().config().latency = time::milliseconds(80);
  auto shop = bench.socket("shop"), customer = bench.socket("customer");
  sim::buffers papers(100);
  kitchen oven;
  bool first = false, second = false; // answers

  const auto gone = bench.between(time::seconds(0), time::milliseconds(200));
  bench.after(gone, "the memory is gone", [&] { papers.out = true; });
  bench.after(gone + time::seconds(3), "there is some again", [&] { papers.out = false; });

  bench.start("shop", run_shop(bench.loop, shop, papers, oven, bench.closing()));
  const auto order = [&](std::string_view what, bool& thanked) {
    return order_pizza(bench.loop, customer, papers, shop.local_endpoint(), what, thanked);
  };
  bench.run_first(order("pizza, order 17", first));
  bench.run(order("pizza, order 18", second));

  bench.must(first && second, "each order has an answer in the end");
  bench.must(oven.empty == 0, "no order is empty");
  bench.must(papers.in_use() == 0, "every buffer comes back");
}
// guide: end

int main() { return sim::search(1000, evening_without_memory) ? 0 : 1; }
