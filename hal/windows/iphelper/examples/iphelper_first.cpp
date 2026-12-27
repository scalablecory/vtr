// Prints what this machine's network looks like: whom it asks for names, and which address
// others can reach it at. Give it a connection's name, "WLAN" for one, to see that one.
#include <array>
#include <cstdio>
#include <exception>
#include <vtr/core/output.hpp>
#include <vtr/iphelper/network.hpp>

namespace io = vtr::io;
namespace iphelper = vtr::iphelper;

namespace {

void print(const char* what, const io::ipv4_address& address) {
  char text[32] = {};
  io::format(address, text);
  std::printf("%-12s %s\n", what, text);
}

int show(const char* name) {
  std::array<io::ipv4_address, 3> servers{};
  const std::size_t count = iphelper::name_servers(servers);
  if (count != 0)
    print("name server:", servers[0]); // the first to ask, and the others when it is silent
  else
    std::puts("name server: none");

  const std::uint32_t index =
      name != nullptr ? iphelper::find_interface(name) : iphelper::default_interface();
  if (index == 0) {
    std::puts(name != nullptr ? "no such connection" : "no IPv4 network");
    return name != nullptr ? 1 : 0;
  }
  const iphelper::interface_state home = iphelper::read_interface(index, {});
  print("address:", home.address);
  print("mask:", home.mask);
  std::printf("%-12s %s\n", "connected:", home.running ? "yes" : "no");
  return 0;
}

} // namespace

int main(int argc, char** argv) {
  try {
    return vtr::end_of_output(show(argc > 1 ? argv[1] : nullptr));
  } catch (const std::exception& e) { // Windows refused the question
    std::printf("%s\n", e.what());
    return 1;
  }
}
