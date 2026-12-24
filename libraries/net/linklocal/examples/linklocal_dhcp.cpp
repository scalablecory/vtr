// A machine that takes the address of a DHCP server when there is one, and one of its own when
// there is none. The router comes after a minute and is pulled out after an hour.
#include "any_address.hpp"
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;

namespace {

// guide: report
// Tells of each new address. A display would draw it, and a name service would be told.
vtr::task<void> report(any_address& address, vtr::exec::executor& loop, io::cancel_token stop) {
  io::ipv4_address shown;
  while (!stop.requested()) {
    if (address.address() != shown) {
      shown = address.address();
      char text[16] = {};
      io::format(shown, text);
      std::printf("%6.0f s: %s%s\n", static_cast<double>(loop.now().ns) * 1e-9, text,
                  shown.is_any()          ? " (none)"
                  : address.from_server() ? ""
                                          : ", our own");
    }
    co_await address.wait_for_change(stop);
  }
}
// guide: end

vtr::task<void> router_comes_and_goes(workshop& w, io::cancel_source& stop,
                                      io::cancel_source& display_off) {
  co_await w.loop.sleep_for(vtr::time::seconds(60));
  std::printf("%6.0f s: (the router is plugged in)\n", w.seconds());
  w.router = true;
  co_await w.loop.sleep_for(vtr::time::seconds(3540));
  std::printf("%6.0f s: (it is pulled out)\n", w.seconds());
  w.router = false;
  co_await w.loop.sleep_for(vtr::time::seconds(3600));
  std::printf("%6.0f s: (the program stops its network)\n", w.seconds());
  stop.request_cancel();
  co_await w.loop.sleep_for(vtr::time::seconds(1));
  display_off.request_cancel();
}

vtr::task<void> both(workshop& w) {
  // guide: use
  any_address address(w.machine, w.card, w.loop, vtr::random::key{1, 2}, vtr::random::key{3, 4});
  io::cancel_source display_off;
  io::linked_cancel_source stop(display_off.token()); // whoever stops the display stops both
  co_await vtr::exec::when_all(display_off, address.run(stop.token()),
                               report(address, w.loop, display_off.token()),
                               router_comes_and_goes(w, stop.source(), display_off));
  // guide: end
}

} // namespace

int main() {
  workshop w;
  return w.run(both(w)) ? 0 : 1;
}
