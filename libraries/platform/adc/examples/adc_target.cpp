// Target program of decision 0243: a battery in volts, and the mean of an input that carries
// the hum of the mains, without a code or a byte in sight. In no CMakeLists.txt: it does not
// compile until the calls exist.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>

namespace adc = vtr::adc;

// guide: battery
// Two equal resistors halve the battery's voltage, which is more than the converter takes.
vtr::task<void> show_battery(adc::channel auto& input) {
  const auto volts = co_await adc::read_volts(input);
  if (!volts)
    std::puts(describe(volts.error()));
  else if (*volts >= adc::most_volts(input)) // the converter cannot count higher
    std::printf("the battery has %.2f V or more\n", 2 * *volts);
  else
    std::printf("the battery has %.2f V\n", 2 * *volts);
}
// guide: end

// guide: mean
// 100 ms are 5 whole periods of 50 Hz and 6 of 60 Hz: over them the hum adds up to nothing.
// `memory` outlives the converter, which writes to it.
vtr::task<adc::result<float>> mean(adc::channel auto& input, adc::samples<100>& memory) {
  const auto got = co_await adc::measure(input, memory, 1000); // a thousand a second
  if (!got)
    co_return std::unexpected(got.error()); // a gap is an error here: these were not 100 ms
  float sum = 0;
  for (const float volts : *got)
    sum += volts;
  co_return sum / 100;
}
// guide: end

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  adc::samples<100> memory;
  adc::sim::converter<2> converter; // 12 bits, 3.3 V
  auto battery = converter.attach(0), sensor = converter.attach(1);
  if (!battery || !sensor)
    return 1;

  converter.set_input(0, 1'850'000); // the bench: 1.85 V on the pin
  vtr::exec::run(time, show_battery(*battery), world, converter);

  // 1.2 V with 100 mV of 50 Hz on it, a new value each half millisecond.
  for (int i = 0; i < 1000; ++i)
    world.after(vtr::time::microseconds(500 * i), [&converter, i] {
      converter.set_input(
          1, static_cast<std::uint64_t>(
                 1'200'000 + 100'000 * std::cos(2 * std::numbers::pi * 50 * i * 0.0005)));
    });
  const auto volts = vtr::exec::run(time, mean(*sensor, memory), world, converter);
  std::printf("on average %.2f V\n", volts ? *volts : -1.0f);

  converter.fail_next(adc::error::samples_lost); // the program was busy for too long
  const auto torn = vtr::exec::run(time, mean(*sensor, memory), world, converter);
  std::puts(torn ? "?" : describe(torn.error()));
}
// Prints:
//   the battery has 3.70 V
//   on average 1.20 V
//   samples were lost: the program did not take them in time
