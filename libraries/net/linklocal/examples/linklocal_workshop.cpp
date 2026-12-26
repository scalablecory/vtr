// A machine and a laptop on one cable, with no router and no server: the machine gives itself
// an address, and the laptop reaches it. The network exists only in this program.
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

namespace {

using agent = linklocal::agent<vtr::exec::executor, vtr::net::link_local_host_adapter>;

template <class Card>
vtr::task<void> machine_life(vtr::net::stack& machine, Card& card, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  vtr::net::link_local_host_adapter host(machine);
  agent own_address(loop, host, {.seed = secret, .mac = machine.mac()});

  // When another machine takes the address, choose another one.
  machine.set_address_lost_hook([](void* a) noexcept { static_cast<agent*>(a)->lost(); },
                                &own_address);
  // Lets all others hear who has the address, and not only who asked for it.
  vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);

  co_await own_address.run(stop); // and your program beside it, in a vtr::exec::when_all
  machine.set_address_lost_hook(nullptr, nullptr);
}

// guide: look
vtr::task<void> somebody(workshop& w, io::cancel_source& stop) {
  while (w.machine.interface().address.is_any())
    co_await w.loop.sleep_for(vtr::time::milliseconds(100));
  char text[16] = {};
  io::format(w.machine.interface().address, text);
  std::printf("%4.1f s: the machine is %s\n", w.seconds(), text);
  const bool reached = co_await w.laptop_reaches_machine();
  std::printf("%4.1f s: the laptop %s it\n", w.seconds(), reached ? "reaches" : "does not reach");
  stop.request_cancel();
}

vtr::task<void> both(workshop& w) {
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, machine_life(w.machine, w.card, w.loop, vtr::random::key{1, 2}, stop.token()),
      somebody(w, stop));
}
// guide: end

} // namespace

int main() {
  workshop w;
  return w.run(both(w)) ? 0 : 1;
}
