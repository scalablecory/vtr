// One evening of a pizza shop, on a radio that is as bad as its seed says.
#pragma once

#include "pizza.hpp"

#include <vtr/sim/test_bench.hpp>

template <class Kitchen>
void evening(sim::test_bench& bench) {
  bench.network().config() = bench.any_weather();
  auto shop = bench.socket("shop"), customer = bench.socket("customer");
  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  Kitchen oven;
  bool thanked = false;

  bench.start("shop", run_shop(bench.loop, shop, papers, oven, bench.closing()));
  bench.run(
      order_pizza(bench.loop, customer, papers, shop.local_endpoint(), "pizza, order 17", thanked));

  bench.must(oven.pizzas <= 1, "never two pizzas for one order");
  bench.must(oven.pizzas == 1 || !thanked, "no thanks without a pizza");
}
