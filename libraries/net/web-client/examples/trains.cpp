// Shows the next trains from a station.
#include "trains.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: trains STATION"), 1;
  net::run([&](auto& net) { return show_trains(net, argv[1]); });
  return end_of_output(); // 1 when a full disk did not take all of it
} catch (const failure& e) {
  std::println("trains.example: {}", e.what());
  return 1;
}
