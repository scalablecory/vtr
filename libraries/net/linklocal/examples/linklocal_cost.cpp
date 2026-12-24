// What an agent costs in memory and messages: a day alone on a cable.
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/net/host_adapters.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

namespace {

using agent = linklocal::agent<vtr::exec::executor, vtr::net::link_local_host_adapter>;

vtr::task<void> look(workshop& w, io::cancel_source& stop) {
  const auto sent = [&w] { return static_cast<unsigned long long>(w.card.stats().tx_frames); };
  co_await w.loop.sleep_for(vtr::time::seconds(60));
  std::printf("frames sent: %llu in the first minute\n", sent());
  co_await w.loop.sleep_for(vtr::time::seconds(23 * 3600));
  std::printf("             %llu after 23 hours\n", sent());
  stop.request_cancel();
}

vtr::task<void> machine_life(workshop& w) {
  vtr::net::link_local_host_adapter host(w.machine);
  agent own_address(w.loop, host, {.seed = vtr::random::key{1, 2}, .mac = w.machine.mac()});
  std::printf("the agent:   %zu bytes, and its host %zu\n", sizeof own_address, sizeof host);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, own_address.run(stop.token()), look(w, stop));
}

} // namespace

int main() {
  workshop w;
  return w.run(machine_life(w)) ? 0 : 1;
}
