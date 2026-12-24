// Two coffee machines of one make in one house: who gets the name, and how each can have one
// that stays its own.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

vtr::task<void> pass(small_house& house, int seconds) {
  co_await house.loop.sleep_for(vtr::time::seconds(seconds));
}

// guide: own
// "coffee-00002a": a maker gives each network card another number, and here is the end of it.
// The same after each restart.
std::string own_name(const char* what, vtr::io::mac_address mac) {
  char digits[8] = {};
  std::snprintf(digits, sizeof digits, "-%02x%02x%02x", unsigned{mac.bytes[3]},
                unsigned{mac.bytes[4]}, unsigned{mac.bytes[5]});
  return what + std::string(digits);
}
// guide: end

// A machine that is switched on after `wait` seconds and runs until `stop`.
vtr::task<void> coffee_machine(small_house& house, vtr::net::stack& machine, int wait, bool own,
                               io::cancel_token stop) {
  const std::string hostname = own ? own_name("coffee", machine.mac()) : "coffee";
  const std::string title = own ? own_name("Coffee machine", machine.mac()) : "Coffee machine";
  const mdns::service web_page[] = {{.instance = title.c_str(), .type = "_http._tcp", .port = 80}};
  co_await pass(house, wait);
  // Each machine needs a secret of its own. Yours takes it from the machine's entropy.
  name_tag tag(machine, house.loop, vtr::random::key{machine.mac().bytes[5], 2}, hostname.c_str(),
               web_page);
  co_await tag.run(stop);
}

vtr::task<void> list_after(small_house& house, int seconds, io::cancel_source& stop) {
  co_await pass(house, seconds);
  co_await house.list("_http._tcp");
  stop.request_cancel();
}

struct house_of_two {
  small_house house;
  vtr::net::stack& kitchen = house.machine;            // 10.0.0.2
  vtr::net::stack& office = house.net.add_host(3).net; // 10.0.0.3

  // Both are switched on after these many seconds, and run until the laptop has looked.
  vtr::task<void> day(int kitchen_after, int office_after, bool own) {
    io::cancel_source stop;
    co_await vtr::exec::when_all(stop,
                                 coffee_machine(house, kitchen, kitchen_after, own, stop.token()),
                                 coffee_machine(house, office, office_after, own, stop.token()),
                                 list_after(house, 20, stop));
  }
};

// Eight machines are switched on at once. When does the laptop list them all?
vtr::task<void> eight(small_house& house, bool own) {
  io::cancel_source stop;
  for (std::uint8_t i = 0; i < 8; ++i)
    house.loop.spawn(coffee_machine(house, house.net.add_host(20 + i).net, 0, own, stop.token()));
  std::size_t listed = 0;
  while (listed < 8 && house.seconds() < 600)
    listed = (co_await house.laptop.find_services("_http._tcp", {})).size();
  std::printf("%6.0f s: all %zu are listed\n", house.seconds(), listed);
  stop.request_cancel();
  co_await pass(house, 1); // they say goodbye
}

bool eight_of_them(const char* what, bool own) {
  std::puts(what);
  small_house house;
  return house.run(eight(house, own));
}

} // namespace

int main() {
  house_of_two two;
  std::puts("the kitchen's first:");
  bool ran = two.house.run(two.day(0, 5, false));
  std::puts("the office's first:");
  ran &= two.house.run(two.day(5, 0, false));
  std::puts("both at once, after a power cut:");
  ran &= two.house.run(two.day(0, 0, false));
  std::puts("names of their own:");
  ran &= two.house.run(two.day(0, 0, true));
  ran &= eight_of_them("eight at once, of one name:", false);
  ran &= eight_of_them("eight at once, with names of their own:", true);
  return ran ? 0 : 1;
}
