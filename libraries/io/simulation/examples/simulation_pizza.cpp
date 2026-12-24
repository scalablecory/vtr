// One order, on a radio that loses two messages of five.
#include "evening.hpp"

int main() {
  const int pizzas = evening(/*seed=*/4, /*loss=*/0.4, /*careful=*/false);
  std::printf("pizzas: %d\n", pizzas);
}
