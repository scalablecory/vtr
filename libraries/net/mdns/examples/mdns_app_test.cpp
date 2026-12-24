// Tests a program's own behavior when its name is taken, and when its address comes late,
// without a second machine and without a network.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

// guide: code
// The code under test: a coffee machine, whose display tells how to reach it.
struct coffee_machine {
  std::string display = "starting";

  vtr::task<void> run(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    const mdns::service web_page[] = {
        {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
    name_tag tag(machine, loop, secret, "coffee", web_page);
    io::linked_cancel_source both(stop); // or when one of the two ends by an exception
    co_await vtr::exec::when_all(both.source(), tag.run(both.token()),
                                 show(tag, machine, both.token()));
  }

private:
  vtr::task<void> show(name_tag& tag, vtr::net::stack& machine, io::cancel_token stop) {
    while (!stop.requested()) {
      const io::ipv4_address address = machine.interface().address;
      if (tag.name() != nullptr) {
        display = "http://" + std::string(tag.name()) + ".local"; // the name it has, not "coffee"
      } else if (!address.is_any()) {
        char text[16] = {};
        io::format(address, text);
        display = std::string("http://") + text; // while the name is checked
      } else {
        display = "coffee only";
      }
      co_await tag.wait_for_change(stop);
    }
    display = "off";
  }
};
// guide: end

// guide: test
vtr::task<void> look(small_house& house, coffee_machine& machine, io::cancel_source& stop) {
  for (const double seconds : {0.5, 9.5, 20.0}) {
    co_await house.loop.sleep_for(vtr::time::milliseconds(static_cast<int>(seconds * 1000)));
    std::printf("%6.1f s: %s\n", house.seconds(), machine.display.c_str());
    if (house.seconds() >= 10 && house.machine.interface().address.is_any())
      house.machine.configure({io::ipv4_address::from_octets(10, 0, 0, 2), 24, {}});
  }
  stop.request_cancel();
}

vtr::task<void> both(small_house& house, coffee_machine& machine) {
  io::cancel_source stop;
  co_await vtr::exec::when_all(
      stop, machine.run(house.machine, house.loop, vtr::random::key{1, 2}, stop.token()),
      look(house, machine, stop));
}

bool test(const char* what, small_house& house) {
  std::printf("%s\n", what);
  coffee_machine machine;
  const bool ran = house.run(both(house, machine));
  std::printf("   at the end: %s\n", machine.display.c_str());
  return ran;
}
// guide: end

} // namespace

int main() {
  // guide: cases
  small_house alone;
  bool ran = test("alone:", alone);

  small_house with_a_twin;
  name_tag twin(with_a_twin.net.add_host(3).net, with_a_twin.loop, vtr::random::key{3, 4}, "coffee",
                {});
  io::cancel_source stop_twin;
  with_a_twin.loop.spawn(twin.run(stop_twin.token()));
  ran &= test("another machine is coffee already:", with_a_twin);
  stop_twin.request_cancel();
  ran &= with_a_twin.net.run_until([&] { return !twin.running(); });

  small_house without_an_address;
  without_an_address.machine.configure({});
  ran &= test("the address comes after 10 s:", without_an_address);
  // guide: end
  return ran ? 0 : 1;
}
