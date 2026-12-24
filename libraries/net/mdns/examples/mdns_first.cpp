// A coffee machine takes the name coffee.local and offers its web page, and a laptop finds both.
// The network exists only in this program, where time is a number.
#include "small_house.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

// Tells of the name. It becomes ours at `announcing`, and may be another than we asked for.
struct telling {
  void state_changed(mdns::state now, const char* name) noexcept {
    if (now == mdns::state::announcing)
      std::printf("        this machine is %s.local\n", name);
  }
};

// The last number: one service.
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, telling,
                                  vtr::alloc::default_pool, 1>;

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, mdns::port);
  if (!socket || !machine.join_group(mdns::group)) {
    std::puts("this program has a responder already, or its stack is full");
    co_return;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  const mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  responder names(*socket, loop, buffers, &vtr::net::interface_address, &machine,
                  {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
  if (!names.set_services(web_page)) {
    std::puts("a text in web_page is not allowed, or too long");
    co_return;
  }
  co_await names.run(stop); // and your program beside it, in a vtr::exec::when_all
}

// The laptop: looks before the machine is on, while it is on, and after.
vtr::task<void> somebody(small_house& house, io::cancel_source& start, io::cancel_source& stop) {
  co_await house.type_in("coffee.local");
  start.request_cancel();
  co_await house.loop.sleep_for(vtr::time::seconds(2));
  co_await house.type_in("coffee.local");
  co_await house.list("_http._tcp");
  stop.request_cancel();
  co_await house.type_in("coffee.local");
}

vtr::task<void> switched_on(small_house& house, io::cancel_token start, io::cancel_source& stop) {
  (void)co_await house.loop.sleep_for(vtr::time::seconds(3600), start);
  co_await machine_life(house.machine, house.loop, vtr::random::key{1, 2}, stop.token());
}

vtr::task<void> both(small_house& house) {
  io::cancel_source start, stop;
  co_await vtr::exec::when_all(stop, switched_on(house, start.token(), stop),
                               somebody(house, start, stop));
}

} // namespace

int main() {
  small_house house;
  return house.run(both(house)) ? 0 : 1;
}
