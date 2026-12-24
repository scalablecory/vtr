// What neighbors can do to an address that a machine has given itself: one has it already, one
// takes it later, and one wants all of them.
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/net/host_adapters.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

namespace {

// Gives each address to the stack, and tells of it.
struct telling_host : vtr::net::link_local_host_adapter {
  explicit telling_host(workshop& w) : link_local_host_adapter(w.machine), shop(&w) {}
  void bind(io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    char text[16] = {};
    io::format(address, text);
    std::printf("%6.1f s: %s\n", shop->seconds(), text);
  }
  workshop* shop;
};

struct machine {
  explicit machine(workshop& w)
      : shop(w), host(w),
        own_address(w.loop, host, {.seed = vtr::random::key{1, 2}, .mac = w.machine.mac()}) {
    w.machine.set_address_lost_hook(
        [](void* self) noexcept {
          auto* m = static_cast<machine*>(self);
          std::printf("%6.1f s: the address is lost\n", m->shop.seconds());
          m->own_address.lost();
        },
        this);
  }
  machine(const machine&) = delete;
  machine& operator=(const machine&) = delete;
  ~machine() { shop.machine.set_address_lost_hook(nullptr, nullptr); }

  workshop& shop;
  telling_host host;
  linklocal::agent<vtr::exec::executor, telling_host> own_address;
};

using neighbor = vtr::task<void> (*)(workshop&, machine&, io::cancel_token);

// Has the address that the machine takes first: that follows from its network card alone.
vtr::task<void> has_it(workshop& w, machine&, io::cancel_token) {
  w.net.add_host(30, {linklocal::first_candidate(w.machine.mac()), 0, {}});
  co_return;
}

// Is given the machine's address by hand, after a minute.
vtr::task<void> takes_it(workshop& w, machine&, io::cancel_token stop) {
  (void)co_await w.loop.sleep_for(vtr::time::seconds(60), stop);
  std::printf("%6.1f s: (a neighbor takes the address)\n", w.seconds());
  auto& thief = w.net.add_host(30, false).net;
  for (int i = 0; i < 2; ++i) { // at the first claim the machine says "mine"; then it gives in
    thief.configure({w.machine.interface().address, 0, {}});
    (void)co_await w.loop.sleep_for(vtr::time::seconds(1), stop);
  }
}

// Takes each address that the machine tries, for ten minutes.
vtr::task<void> takes_all(workshop& w, machine& m, io::cancel_token stop) {
  auto& thief = w.net.add_host(30, false).net;
  while (!stop.requested() && w.seconds() < 600) {
    thief.configure({m.own_address.state().address(), 0, {}});
    (void)co_await w.loop.sleep_for(vtr::time::milliseconds(200), stop);
  }
  thief.configure({});
  const auto& s = m.own_address.state().stats();
  std::printf("%6.1f s: (it stops, after %llu addresses)\n", w.seconds(),
              static_cast<unsigned long long>(s.conflicts));
}

vtr::task<void> quarter_of_an_hour(workshop& w, io::cancel_source& stop) {
  co_await w.loop.sleep_for(vtr::time::seconds(900));
  stop.request_cancel();
}

vtr::task<void> both(workshop& w, neighbor who) {
  machine m(w);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, m.own_address.run(stop.token()), who(w, m, stop.token()),
                               quarter_of_an_hour(w, stop));
}

bool meet(const char* what, neighbor who) {
  std::puts(what);
  workshop w;
  return w.run(both(w, who));
}

} // namespace

int main() {
  bool ran = meet("a neighbor has the address already", has_it);
  ran &= meet("a neighbor takes it later", takes_it);
  ran &= meet("a neighbor takes every address", takes_all);
  return ran ? 0 : 1;
}
