// Shows when the clinic is open. The name server that is asked is on the command line: its
// address, and the name that its certificate has to have.
#include "clinic.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 3)
    return std::puts("usage: clinic ADDRESS NAME"), 1;
  net::run([&](auto& plain) {
    return show_hours_in_private(plain, {.address = argv[1], .name = argv[2]});
  });
  return end_of_output(); // 1 when a full disk did not take all of it
} catch (const failure& e) {
  std::println("clinic.example: {}", e.what());
  return 1;
}
