// A beacon that sends for as long as the flight lasts, over a radio that fails at times.
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// Stands in for a radio. It takes a second to send, and has no link from 20 s to 40 s.
task<void> send_position(exec::executor& ex, io::cancel_token stop) {
  (void)co_await ex.sleep_for(time::seconds(1), stop);
  if (seconds(ex) > 20 && seconds(ex) < 40)
    raise<connection_failure>(errc::network_unreachable);
}

// guide: beacon
task<void> beacon(exec::executor& ex, io::cancel_token stop) {
  while (!stop.requested()) {
    time::duration pause = time::seconds(9);
    try {
      co_await send_position(ex, stop);
      std::printf("%2d s: position sent\n", seconds(ex));
    } catch (const failure& e) { // the radio, or no memory
      std::printf("%2d s: no position: %s\n", seconds(ex), e.what());
      pause = time::seconds(4); // sooner than usual
    }
    (void)co_await ex.sleep_for(pause, stop);
  }
  std::printf("%2d s: the beacon is off\n", seconds(ex));
}
// guide: end

// guide: flight
task<void> flight(exec::executor& ex, io::cancel_source& landed) {
  if (!ex.spawn(beacon(ex, landed.token()), "beacon")) // starts it and goes on
    std::puts("no memory for the beacon");
  co_await ex.sleep_for(time::seconds(45));
  std::printf("%2d s: landed\n", seconds(ex));
  landed.request_cancel();
}
// guide: end

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock(world);
  // guide: main
  io::cancel_source landed;
  exec::executor ex{time::clock_ref(clock)};
  exec::run(ex, flight(ex, landed), world); // returns when flight does
  exec::drain(ex, world);                   // returns when the beacon is off, too
  // guide: end
}
