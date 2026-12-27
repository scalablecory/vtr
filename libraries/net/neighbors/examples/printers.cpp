// Says which printers are in this computer's network.
#include "printers.hpp"

#include <print>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main() try {
  std::print("{}", vtr::net::run([](auto& net) { return list_printers(net); }));
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const vtr::failure& e) {
  std::println("{}", e.what());
  return 1;
}
