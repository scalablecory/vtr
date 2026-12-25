// Looks at a battery once a second, and warns when it runs low.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>

namespace adc = vtr::adc;

// guide: watch
// Warns below 3.3 V, and once: a battery near the limit must climb 0.1 V to count as well again.
vtr::task<void> watch(vtr::exec::executor& time, adc::channel auto& input,
                      vtr::io::cancel_token stop) {
  for (bool low = false; !stop.requested();) {
    if (const auto volts = co_await adc::read_volts(input, stop)) {
      const float battery = 2 * *volts; // two equal resistors halve it
      if (!low && battery < 3.3f) {
        std::printf("%3d s: the battery is low\n", static_cast<int>(time.now().ns / 1'000'000'000));
        low = true;
      }
      low = low && battery < 3.4f;
    } else if (volts.error() != adc::error::canceled) {
      std::puts(describe(volts.error())); // and another try in a second
    }
    co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}
// guide: end

int main() {
  // guide: together
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  if (!input)
    return 1;

  // The battery loses 10 mV a second from 3.6 V on, and is charged after a minute.
  for (int s = 0; s <= 100; ++s)
    world.after(vtr::time::seconds(s), [&converter, s] {
      converter.set_input(0, static_cast<std::uint64_t>(s < 60 ? 1'800'000 - 5000 * s : 2'000'000));
    });
  world.after(vtr::time::milliseconds(10'500), [&] { converter.fail_next(adc::error::timeout); });
  vtr::io::cancel_source stop;
  world.after(vtr::time::seconds(100), [&] { stop.request_cancel(); });

  vtr::exec::run(time, watch(time, *input, stop.token()), world, converter);
  std::printf("%3d s: stopped\n", static_cast<int>(time.now().ns / 1'000'000'000));
  // guide: end
}
