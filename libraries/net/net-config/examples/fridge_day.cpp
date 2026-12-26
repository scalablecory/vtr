// A fridge with no operating system that reports its temperature, and a bad day of its network.
#include "lab.hpp"

#include <print>
#include <string_view>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

void display(auto& net, std::string_view line) {
  std::println("{:3} s: {}", net.loop().now().ns / 1'000'000'000, line);
}

// Every ten seconds, for as long as the fridge is on.
task<void> report(auto& net, io::cancel_token off) {
  web::client web(net);
  while (!off.requested()) {
    try {
      const auto answer =
          co_await web.post("http://lab.example/fridges/3", "4.0", {.within = 15_s}, off);
      if (answer)
        display(net, answer->ok() ? "sent" : answer->reason());
    } catch (const failure& e) { // no cable, no address, no such name, nobody answers
      display(net, e.what());
    }
    (void)co_await net.loop().sleep_for(10_s, off);
  }
}

// What happens to it.
task<void> bad_day(auto& net, laboratory& lab, io::cancel_source& off) {
  exec::executor& loop = net.loop();
  (void)co_await loop.sleep_for(12_s);
  net.card().unplug(); // somebody trips over the cable
  (void)co_await loop.sleep_for(2_s);
  net.card().plug_in();
  (void)co_await loop.sleep_for(16_s);
  net.card().unplug(); // the cleaner needs the socket
  (void)co_await loop.sleep_for(25_s);
  net.card().plug_in();
  (void)co_await loop.sleep_for(25_s);
  lab.close();
  (void)co_await loop.sleep_for(15_s);
  off.request_cancel();
}

int main() {
  net::testing::office office; // a network that exists only here: its hours take no time
  laboratory lab(office);
  net::testing::office_board board(office);

  net::machine net(board, {.hostname = "fridge-3"});
  io::cancel_source off;
  net::run(net, [&](auto& on) -> task<void> {
    on.loop().spawn(bad_day(on, lab, off));
    return report(on, off.token());
  });
}
