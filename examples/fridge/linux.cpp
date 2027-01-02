// The fridge on Linux and Windows, on the network of the system.
#include "fridge.hpp"

#include <cstdio>
#include <vtr/allocators/new_or_crash.hpp>
#include <vtr/net/system_network.hpp>

// guide: system
int main() try {
  fridge inside([](std::string_view line) {
    std::printf("%.*s\n", static_cast<int>(line.size()), line.data());
    std::fflush(stdout);
  });
  vtr::net::run([&](auto& net) { return report(net, inside); });
} catch (const vtr::failure& e) { // this system gives no sockets
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
// guide: end
