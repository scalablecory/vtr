// A laptop looks for a coffee machine before, while and after it is on. The network exists only in
// this program, where time is a number.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;

namespace {

// guide: house
vtr::task<void> somebody(small_house& house, name_tag& tag, io::cancel_source& stop) {
  co_await house.type_in("coffee.local");
  house.loop.spawn(tag.run(stop.token())); // somebody switches the machine on
  co_await house.loop.sleep_for(vtr::time::seconds(2));
  co_await house.type_in("coffee.local");
  co_await house.list("_http._tcp");
  stop.request_cancel(); // and off
  co_await house.type_in("coffee.local");
}
// guide: end

} // namespace

int main() {
  small_house house;
  const vtr::mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop;
  return house.run(somebody(house, tag, stop)) && !tag.running() ? 0 : 1;
}
