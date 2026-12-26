// Shows the next trains from a station.
#include "trains.hpp"

#include <cstdio>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
} catch (const failure& e) {
  std::println("trains.example: {}", e.what());
  return 1;
}
