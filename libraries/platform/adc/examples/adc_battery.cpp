// Reads the voltage of a battery on a simulated converter.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/exec/run.hpp>

namespace adc = vtr::adc;

// Two equal resistors halve the battery's voltage, which is more than the converter takes.
vtr::task<void> show(adc::channel auto& input) {
  const auto volts = co_await adc::read_volts(input);
  if (!volts)
    std::puts(describe(volts.error()));
  else if (*volts >= adc::most_volts(input)) // the converter cannot count higher
    std::printf("the battery has %.2f V or more\n", 2.0 * *volts);
  else
    std::printf("the battery has %.2f V\n", 2.0 * *volts);
}

int main() {
  adc::sim::converter<4> converter; // 4 inputs, 12 bits, 3.3 V
  auto input = converter.attach(0);
  if (!input)
    return 1;
  for (const unsigned microvolts : {1'850'000, 3'400'000}) {
    converter.set_input(0, microvolts); // the bench: 1.85 V on the pin, then 3.4
    vtr::exec::run(show(*input), converter);
  }
}
