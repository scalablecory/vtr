// The repaired shop, over a thousand evenings.
#include "evening.hpp"

#include <set>
#include <string>
#include <vtr/sim/search.hpp>

// guide: kitchen
struct kitchen {
  int pizzas = 0;
  std::set<std::string> baked{}; // the orders that it knows

  void take(std::string_view order) {
    if (baked.emplace(order).second)
      ++pizzas;
  }
};
// guide: end

int main() { return sim::search(1000, evening<kitchen>) ? 0 : 1; }
