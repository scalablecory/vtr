// The fridge of fridge.hpp, and a bad day of its network: a test that needs no network and no time.
#include "fridge.hpp"
#include "lab.hpp"

#include <print>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>

// What happens to it.
task<void> bad_day(auto& net, laboratory& lab, io::cancel_source& off) {
  exec::executor& loop = net.loop();
  (void)co_await loop.sleep_for(12_s);
  std::println("12 s: somebody trips over the cable, and puts it back");
  net.card().unplug();
  (void)co_await loop.sleep_for(2_s);
  net.card().plug_in();
  (void)co_await loop.sleep_for(16_s);
  std::println("30 s: the cleaner needs the socket");
  net.card().unplug();
  (void)co_await loop.sleep_for(25_s);
  std::println("55 s: the cable is back");
  net.card().plug_in();
  (void)co_await loop.sleep_for(25_s);
  std::println("80 s: the laboratory closes");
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
    return keep_cold(on, off.token());
  });
}
