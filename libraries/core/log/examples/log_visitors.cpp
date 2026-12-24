// The greenhouse has a web page, and not every visitor means well.
#include "greenhouse.hpp"

using namespace vtr;

struct hand_clock {
  time::instant at;
  time::instant now() noexcept { return at; }
};

int main() {
  hand_clock clock;
  log::logger<settings, log::sinks<console>> events(time::clock_ref(clock),
                                                    log::sinks<console>(console(screen{}, {})));

  // guide: visitors
  // One visitor hides a new line and a false entry in what he asks for.
  events.info<log::cat::http, "GET {path}">("/\n+0.000 W heat fire!");

  // Another asks twenty times before the log is written. There is room for 16 records.
  for (int i = 1; i <= 20; ++i)
    events.info<log::cat::http, "GET /photo/{number}">(i);
  // guide: end

  events.drain_some(64);
}
