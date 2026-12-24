// A machine that takes the address of a DHCP server when there is one, and one of its own when
// there is none. The router comes after a minute and is pulled out after an hour.
#include <cstdio>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

// guide: report
// Tells of each new address. A display would draw it.
vtr::task<void> report(net::any_address& address, vtr::exec::executor& loop,
                       io::cancel_token stop) {
  auto seen = address.now();
  while (const auto now = co_await address.wait_for_change(seen, stop)) {
    seen = *now;
    std::printf("%5.0f s: %s (%s)\n", static_cast<double>(loop.now().ns) * 1e-9,
                seen.address.is_any() ? "none" : io::text(seen.address).c_str(),
                seen.from_server ? "a server's" : describe(seen.trouble));
  }
}

vtr::task<void> machine_life(net::testing::office& office, vtr::random::key secret,
                             io::cancel_token stop) {
  net::any_address address(office.machine, office.card, office.loop, {.seed = secret});
  io::linked_cancel_source both(stop);
  co_await vtr::exec::when_all(both.source(), address.run(both.token()),
                               report(address, office.loop, both.token()));
}
// guide: end

int main() {
  net::testing::office office;
  office.dhcp.now = manner::silent;
  io::cancel_source stop;
  office.loop.spawn(machine_life(office, vtr::random::key{1, 2}, stop.token()));

  office.run_for(vtr::time::seconds(60));
  std::puts("   (the router is plugged in)");
  office.dhcp.now = manner::honest;
  office.run_for(vtr::time::seconds(3540));
  std::puts("   (it is pulled out)");
  office.dhcp.now = manner::silent;
  office.run_for(vtr::time::seconds(3600));
  stop.request_cancel();
  return office.run_to_the_end() ? 0 : 1;
}
