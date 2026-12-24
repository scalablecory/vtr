// Reads the voltage of a battery on a simulated converter.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/coro/detached.hpp>

namespace adc = vtr::adc;

// Two equal resistors halve the battery's voltage, which is more than the converter takes.
vtr::task<void> show(adc::channel auto& input) {
  const auto code = co_await input.read();
  if (!code) {
    std::puts("no reading");
    co_return;
  }
  const auto at_pin = adc::to_microvolts(*code, input.bits(), input.reference_uv());
  std::printf("code %u: the battery has %u mV\n", *code, static_cast<unsigned>(2 * at_pin / 1000));
}

int main() {
  adc::sim::converter<4> converter; // 4 inputs, 12 bits, 3.3 V
  auto input = converter.attach(0);
  if (!input)
    return 1;
  converter.set_input(0, 1'850'000); // the bench: 1.85 V on the pin

  vtr::start_detached(show(*input));
  while (converter.next_due() != vtr::time::instant::max()) {
    converter.advance_to(converter.next_due()); // simulated time
    converter.poll();                           // finishes what is due, and the task runs
  }
}
