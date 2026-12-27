// Says how wrong this computer's clock is. The user names the time server.
#include "clock_check.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: clock_check TIME-SERVER"), 1;
  vtr::net::run([&](auto& net) { return check_clock(net, argv[1]); });
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}: {}", argv[1], e.what());
  return 1;
}
