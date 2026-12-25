// A ticket machine whose own network cable is pulled out and put back, in an office where the
// cable loses a frame in ten.
#include <cstdio>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;

struct ticket_machine {
  net::stack& machine;
  vtr::exec::executor& loop;
  net::leased_address address{machine, loop, {.seed = {1, 2}}};
  net::machine_name<> names{machine, loop, {.seed = {3, 4}, .hostname = "tickets"}};
  net::service_browser printers{names, "_ipp._tcp"};

  vtr::task<void> run(io::cancel_token stop) {
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), address.run(all.token()), names.run(all.token()),
                                 printers.run(all.token()));
  }
  std::string screen() {
    const auto now = address.now();
    std::string shown =
        now.address.is_any() ? describe(now.trouble) : io::text(now.address).c_str();
    printers.each(
        [&](const vtr::mdns::service_news& one) { shown += ", " + std::string(one.name); });
    return shown;
  }
};

// guide: cable
int main() {
  net::testing::office office;
  office.network.seg.config().loss = 0.1;
  office.dhcp.lease_seconds = 600;
  office.add_neighbor("laser", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  ticket_machine tickets(office.machine, office.loop);
  io::cancel_source stop;
  office.loop.spawn(tickets.run(stop.token()));

  const auto after = [&](int seconds, const char* what) {
    office.run_for(vtr::time::seconds(seconds));
    std::printf("%s: %s\n", what, tickets.screen().c_str());
  };
  after(60, "a minute after the start");
  office.unplug();
  after(60, "a minute without the cable");
  after(240, "five minutes");
  after(600, "a quarter of an hour");
  office.plug_in();
  after(60, "a minute after it is back");
  office.finish(stop);
}
// guide: end
