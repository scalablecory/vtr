// Why does nobody find this machine? One trouble after the other, what the program can say of
// it, and what the laptop sees.
#include "name_tag.hpp"
#include "small_house.hpp"

#include <cstdio>
#include <vector>
#include <vtr/exec/when_all.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

namespace {

constexpr mdns::service web_page[] = {
    {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};

// guide: report
// Tells of each new name, and once a minute what it hears. Runs beside `tag`.
vtr::task<void> report(name_tag& tag, vtr::exec::executor& loop, io::cancel_token stop) {
  const auto now = [&loop] { return static_cast<double>(loop.now().ns) * 1e-9; };
  mdns::responder_stats before = tag.state().stats();
  vtr::time::instant next = loop.now() + vtr::time::seconds(60);
  bool had_name = false;
  while (!stop.requested()) {
    io::linked_cancel_source late(stop);
    vtr::exec::executor::deadline timer(loop, late.source(), next);
    co_await tag.wait_for_change(late.token());
    const char* name = tag.name();
    if (name != nullptr && !had_name)
      std::printf("%6.1f s: we are %s.local\n", now(), name);
    had_name = name != nullptr;
    if (loop.now() >= next && !stop.requested()) {
      std::printf("%6.1f s: %s\n", now(), why_not_found(before, tag));
      before = tag.state().stats();
      next = loop.now() + vtr::time::seconds(60);
    }
  }
}
// guide: end

vtr::task<void> run(name_tag& tag, vtr::exec::executor& loop, io::cancel_source& stop) {
  co_await vtr::exec::when_all(stop, tag.run(stop.token()), report(tag, loop, stop.token()));
}

vtr::task<void> pass(small_house& house, int seconds) {
  co_await house.loop.sleep_for(vtr::time::seconds(seconds));
}

vtr::task<void> run_later(name_tag& tag, small_house& house, io::cancel_source& stop) {
  co_await pass(house, 5);
  co_await run(tag, house.loop, stop);
}

// The laptop looks once, after 30 s. A minute later the machine is switched off.
vtr::task<void> look(small_house& house, io::cancel_source& stop) {
  co_await pass(house, 30);
  co_await house.type_in("coffee.local");
  co_await house.list("_http._tcp");
  co_await pass(house, 60);
  stop.request_cancel();
}

vtr::task<void> alone(small_house& house) {
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, run(tag, house.loop, stop), look(house, stop));
}

vtr::task<void> without_an_address(small_house& house) {
  house.machine.configure({});
  co_await alone(house);
}

vtr::task<void> not_in_the_group(small_house& house) {
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  house.machine.leave_group(mdns::group); // as a switch or a Wi-Fi that swallows the questions
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, run(tag, house.loop, stop), look(house, stop));
}

vtr::task<void> look_for_a_printer(small_house& house, io::cancel_source& stop) {
  co_await pass(house, 30);
  co_await house.list("_ipp._tcp");
  co_await pass(house, 60);
  stop.request_cancel();
}

vtr::task<void> another_type(small_house& house) {
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, run(tag, house.loop, stop), look_for_a_printer(house, stop));
}

vtr::task<void> the_name_is_taken(small_house& house) {
  name_tag older(house.net.add_host(3).net, house.loop, vtr::random::key{3, 4}, "coffee", {});
  name_tag tag(house.machine, house.loop, vtr::random::key{1, 2}, "coffee", web_page);
  io::cancel_source stop;
  co_await vtr::exec::when_all(stop, older.run(stop.token()), run_later(tag, house, stop),
                               look(house, stop));
}

template <class Program>
bool trouble(const char* what, Program program) {
  std::puts(what);
  small_house house;
  return house.run(program(house));
}

} // namespace

int main() {
  bool ran = trouble("all is well", alone);
  ran &= trouble("no address", without_an_address);
  ran &= trouble("questions do not reach us", not_in_the_group);
  ran &= trouble("somebody looks for a printer", another_type);
  ran &= trouble("another machine has the name", the_name_is_taken);
  return ran ? 0 : 1;
}
