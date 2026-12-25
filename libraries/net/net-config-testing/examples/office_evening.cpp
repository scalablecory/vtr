// A ticket machine that finds its own printer, and its test: an evening on which the office's
// network does what networks do.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/exec/when_all.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine_name.hpp>
#include <vtr/net_config/service_browser.hpp>
#include <vtr/net_config/testing/office.hpp>

namespace io = vtr::io;
namespace net = vtr::net;
using net::testing::manner;

// guide: program
struct ticket_machine {
  std::string trouble = "starting";
  std::string printer; // empty: none

  // What stands on its screen.
  std::string screen() const {
    if (!trouble.empty())
      return "no network: " + trouble;
    return printer.empty() ? "no printer" : "prints on " + printer;
  }

  vtr::task<void> run(net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
                      io::cancel_token stop) {
    net::leased_address address(machine, loop, {.seed = secret});
    net::machine_name names(machine, loop, {.seed = secret, .hostname = "tickets"});
    net::service_browser printers(names, "_ipp._tcp");
    io::linked_cancel_source all(stop);
    co_await vtr::exec::when_all(all.source(), address.run(all.token()), names.run(all.token()),
                                 printers.run(all.token()), follow(address, all.token()),
                                 follow(printers, all.token()));
  }

private:
  vtr::task<void> follow(net::leased_address& address, io::cancel_token stop) {
    auto now = address.now();
    while (true) {
      trouble = now.address.is_any() ? describe(now.trouble) : "";
      const auto next = co_await address.wait_for_change(now, stop);
      if (!next)
        co_return;
      now = *next;
    }
  }
  vtr::task<void> follow(net::service_browser& printers, io::cancel_token stop) {
    while (co_await printers.next(stop)) { // one came, moved or went
      printer.clear();
      printers.each([this](const vtr::mdns::service_news& one) {
        if (printer.empty()) // any will do
          printer = std::string(one.name) + " at " + io::text(one.address).c_str();
      });
    }
  }
};
// guide: end

// guide: test
int main() {
  net::testing::office office;
  office.dhcp.now = manner::silent; // somebody has yet to start the server
  ticket_machine tickets;
  io::cancel_source stop;
  office.loop.spawn(tickets.run(office.machine, office.loop, vtr::random::key{1, 2}, stop.token()));

  const auto after = [&](int seconds, const char* what) {
    office.run_for(vtr::time::seconds(seconds)); // takes no time
    std::printf("%s: %s\n", what, tickets.screen().c_str());
  };
  after(60, "the DHCP server is off");
  office.dhcp.now = manner::honest;
  after(120, "it is on");

  auto& laser =
      office.add_neighbor("laser", {.instance = "Laser", .type = "_ipp._tcp", .port = 631});
  after(5, "a printer comes");
  std::printf("a laptop finds tickets.local: %s\n",
              office.laptop_finds("tickets.local") ? "yes" : "no");
  laser.switch_off(); // says goodbye
  after(5, "it is switched off");
  laser.switch_on();
  after(5, "and on");
  laser.pull_plug(); // says nothing, and its last word is good for two minutes
  after(60, "a minute after its plug is pulled");
  after(90, "after two and a half");

  stop.request_cancel();
  if (!office.run_to_the_end())
    std::abort(); // a task still runs, and uses what the end of main would destroy
}
// guide: end
