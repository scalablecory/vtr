// A device at a door, without an operating system and without a clock. It asks for the time when
// it starts, and from then on writes down when somebody comes in.
#include "office_clock.hpp"

#include <optional>
#include <print>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/timebase/text.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: diary
task<void> keep_diary(auto& net) {
  std::optional<ntp::answer> clock;
  while (!clock) {
    try {
      clock = co_await ntp::ask(net, "time.example");
    } catch (const failure& e) { // the network may still be asleep, or the server
      std::println("no time yet: {}", e.what());
    }
    if (!clock)
      (void)co_await net.loop().sleep_for(5_min);
  }
  for (const time::duration until_next : {7_min, 3_h, 45_s}) {
    (void)co_await net.loop().sleep_for(until_next); // somebody opens the door
    const ntp::reading now = clock->at(net.loop().now());
    std::println("{}  the door opens", timebase::format(now.utc()).c_str());
  }
}
// guide: end

int main() {
  // guide: office
  net::testing::office office;
  net::testing::office_board board(office);
  office_clock server(office);
  io::cancel_source evening;
  office.loop.spawn(server.run(30_s, evening.token())); // it is switched on late
  net::machine net(board, {.hostname = "door"});
  net::run(net, [](auto& on) { return keep_diary(on); });
  office.finish(evening);
  // guide: end
}
