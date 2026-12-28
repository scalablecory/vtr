// A thousand evenings of a pizza shop, up to the first that goes wrong.
#include "evening.hpp"

#include <vtr/sim/search.hpp>

struct kitchen {
  int pizzas = 0;
  void take(std::string_view) { ++pizzas; } // each order that arrives
};

int main() { return sim::search(1000, evening<kitchen>) ? 0 : 1; }
