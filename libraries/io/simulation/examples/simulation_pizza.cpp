// One order, on a radio that loses two messages of five.
#include "evening.hpp"

int main() {
  const sim::datagram_config storm{.latency = time::milliseconds(80), .loss = 0.4};
  std::printf("pizzas: %d\n", evening(/*seed=*/4, storm, /*careful=*/false).pizzas);
}
