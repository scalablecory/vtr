// A machine that had a server's address in a house is carried to a workshop, where one cable
// joins it to a laptop. With and without a word to it that the cable is in again.
#include "any_address.hpp"
#include "workshop.hpp"

#include <cstdio>
#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;

namespace {

vtr::task<void> tell(workshop& w, const char* what) {
  char text[16] = {};
  io::format(w.machine.interface().address, text);
  const bool reached = co_await w.laptop_reaches_machine();
  std::printf("%6.0f s: %s: %s, and the laptop %s it\n", w.seconds(), what, text,
              reached ? "reaches" : "does not reach");
}

vtr::task<void> carry(workshop& w, any_address& address, bool say_so, io::cancel_source& stop) {
  w.router = true;
  co_await w.loop.sleep_for(vtr::time::seconds(60));
  std::printf("%6.0f s: in the house: %s\n", w.seconds(),
              address.from_server() ? "a server's address" : "no server");
  w.router = false; // the workshop has no server
  if (say_so)
    address.cable_in();
  co_await w.loop.sleep_for(vtr::time::seconds(30));
  co_await tell(w, "on the laptop's cable");
  co_await w.loop.sleep_for(vtr::time::seconds(600));
  co_await tell(w, "ten minutes later");
  stop.request_cancel();
}

vtr::task<void> both(workshop& w, bool say_so) {
  any_address address(w.machine, w.card, w.loop, vtr::random::key{1, 2}, vtr::random::key{3, 4});
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, address.run(stop.token()), carry(w, address, say_so, stop));
}

bool journey(const char* what, bool say_so) {
  std::puts(what);
  workshop w;
  return w.run(both(w, say_so));
}

} // namespace

int main() {
  bool ran = journey("nobody tells it", false);
  ran &= journey("with cable_in()", true);
  return ran ? 0 : 1;
}
