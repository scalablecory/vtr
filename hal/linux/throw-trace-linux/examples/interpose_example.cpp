// A bakery's program finds out which price was asked for in vain, although the exception comes
// from inside std::vector and is caught far away.
#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/throw_trace/print.hpp>

// guide: bakery
static double price_of(const std::vector<double>& prices, std::size_t cake) {
  return prices.at(cake);
}

static double add_up(const std::vector<double>& prices) {
  return price_of(prices, 0) + price_of(prices, 7);
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({3.20, 2.80}));
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
// guide: end
