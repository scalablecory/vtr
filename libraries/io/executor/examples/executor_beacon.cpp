// A beacon that sends for as long as the flight lasts, over a radio that fails at times.
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// Stands in for a radio. It takes a second to send, and has no link from 20 s to 40 s.
task<void> send_position(exec::executor& ex, io::cancel_token stop) {
  (void)co_await ex.sleep_for(1_s, stop);
  if (seconds(ex) > 20 && seconds(ex) < 40)
    raise<connection_failure>(errc::network_unreachable);
}

// guide: beacon
task<void> beacon(exec::executor& ex, io::cancel_token stop) {
  time::duration pause;
  do {
    pause = 9_s;
    try {
      co_await send_position(ex, stop);
      std::printf("%2d s: position sent\n", seconds(ex));
    } catch (const failure& e) { // the radio, or no memory
      std::printf("%2d s: no position: %s\n", seconds(ex), e.what());
      pause = 4_s; // sooner than usual
    }
  } while (co_await ex.sleep_for(pause, stop)); // until the wait is cut short
  std::printf("%2d s: the beacon is off\n", seconds(ex));
}
// guide: end

// guide: flight
task<void> fly(exec::executor& ex) {
  co_await ex.sleep_for(45_s);
  std::printf("%2d s: landed\n", seconds(ex));
}

task<void> flight(exec::executor& ex) {
  co_await exec::when_any([&](auto) { return fly(ex); },
                          [&](auto stop) { return beacon(ex, stop); });
}
// guide: end

} // namespace

int main() {
  sim::world world;
  exec::run(world, flight);
}
