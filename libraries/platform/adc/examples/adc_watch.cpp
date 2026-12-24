// Looks at a battery once a second, and warns when it runs low.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/world.hpp>

namespace adc = vtr::adc;

// guide: watch
// Warns below 3.3 V, and once: a battery near the limit must climb 100 mV to count as well again.
vtr::task<void> watch(vtr::exec::executor& time, adc::channel auto& input,
                      vtr::io::cancel_token stop) {
  for (bool low = false; !stop.requested();) {
    if (const auto code = co_await input.read(stop)) {
      const auto at_pin = adc::to_microvolts(*code, input.bits(), input.reference_uv());
      const auto battery_mv = 2 * at_pin / 1000; // two equal resistors halve it
      if (!low && battery_mv < 3300) {
        std::printf("%3d s: the battery is low\n", static_cast<int>(time.now().ns / 1'000'000'000));
        low = true;
      }
      low = low && battery_mv < 3400;
    } else if (code.error() != adc::error::canceled) {
      std::puts("no reading"); // and another try in a second
    }
    co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}
// guide: end

// guide: together
// Moves a simulated device's time along with the executor's.
template <class Device>
struct in_step {
  Device& device;
  vtr::exec::executor& time;
  bool poll() {
    device.advance_to(time.now());
    return device.poll();
  }
  vtr::time::instant next_deadline() const { return device.next_due(); }
};

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  if (!input)
    return 1;

  // The battery loses 10 mV a second from 3.6 V on, and is charged after a minute.
  for (int s = 0; s <= 100; ++s)
    world.at(vtr::time::instant{} + vtr::time::seconds(s), [&converter, s] {
      converter.set_input(0, static_cast<std::uint64_t>(s < 60 ? 1'800'000 - 5000 * s : 2'000'000));
    });
  world.after(vtr::time::milliseconds(10'500), [&] { converter.fail_next(adc::error::timeout); });
  vtr::io::cancel_source stop;
  world.after(vtr::time::seconds(100), [&] { stop.request_cancel(); });

  in_step converter_in_step{converter, time};
  vtr::exec::run(time, watch(time, *input, stop.token()), world, converter_in_step);
  std::printf("%3d s: stopped\n", static_cast<int>(time.now().ns / 1'000'000'000));
}
// guide: end
