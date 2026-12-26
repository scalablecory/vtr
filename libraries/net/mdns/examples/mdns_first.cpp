// A coffee machine at 192.0.2.2 takes the name coffee.local and offers its web page, until Ctrl-C.
// The others on its network are Linux, at the other end of the TAP device tap0.
#include "tap_machine.hpp"

#include <cstdio>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

// Tells of the name. It becomes ours at `announcing`, and may be another than we asked for.
struct telling {
  void state_changed(mdns::state now, const char* name) noexcept {
    if (now == mdns::state::announcing) {
      std::printf("this machine is %s.local\n", name);
      std::fflush(stdout);
    }
  }
};

// The last number: one service.
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, telling,
                                  vtr::alloc::default_pool, 1>;

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, mdns::port);
  if (!socket || !machine.join_group(mdns::group)) {
    std::puts("this stack has a responder already, or is full");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  const mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  responder names(*socket, loop, buffers, &vtr::net::interface_address, &machine,
                  {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
  if (!names.set_services(web_page)) {
    std::puts("a text in web_page is not allowed, or too long");
    co_return 1;
  }
  co_await names.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() {
  tap_machine machine(
      "tap0", {{0x02, 0x00, 0x00, 0x00, 0x00, 0x02}},
      {.address = io::ipv4_address::from_octets(192, 0, 2, 2), .prefix_length = 24});
  io::cancel_source stop;
  return machine.run(machine_life(machine.net, machine.loop, tap_machine::secret(), stop.token()),
                     stop);
}
