// Says which printers are in this computer's network.
#include "printers.hpp"

#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main() try {
  vtr::net::run([](auto& net) { return say_printers(net); });
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}", e.what());
  return 1;
}
