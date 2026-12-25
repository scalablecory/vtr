// Moves the edges of a running clock by some nanoseconds, without a glitch: it runs a little
// fast or slow for a moment.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp>

namespace si534x = vtr::skyworks::si534x;

// guide: slide
// Makes the output's edges come `seconds` earlier, or later if it is negative; at most 100 ns
// at a time. It runs a tenth of a millionth faster or slower, 10 ms for each nanosecond.
vtr::serial_bus::result<void> slide(auto& output, auto& delay, double seconds) {
  using vtr::serial_bus::device_error;
  if (!(seconds >= -100e-9 && seconds <= 100e-9))
    return std::unexpected(device_error::out_of_range);
  if (!output.known()) // the last slide did not end: call set_offset with your trim first
    return std::unexpected(device_error::sequence);
  const double before = output.offset(); // it may be trimmed already
  const double step = seconds > 0 ? 1e-7 : -1e-7;
  if (output.resolution() > 1e-9)
    return std::unexpected(device_error::unsupported); // its steps are too coarse for this
  const auto moving = output.set_offset(before + step);
  if (moving)
    delay.wait_us(static_cast<std::uint32_t>(seconds / (*moving - before) * 1e6 + 0.5));

  // Back to its frequency, whatever happened: a write that failed may have been taken too.
  auto back = output.set_offset(before);
  for (int tries = 1; !back && tries < 20; ++tries) {
    delay.wait_us(1000); // each costs 0.1 ns
    back = output.set_offset(before);
  }
  if (!back)
    return std::unexpected(back.error()); // it may be fast or slow still
  return moving.transform([](double) {});
}
// guide: end

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);
  vtr::serial_bus::i2c_device bus(controller, 0x74);
  si534x::synth chip(bus, clock);
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
  if (!chip.bring_up(plan) || !chip.enable_outputs(true))
    return 1;

  // guide: use
  auto output = si534x::dco<decltype(chip)>::open(chip, 0, 1e-6);
  if (!output)
    return 1;
  // How much earlier the edges come than those of a 10 MHz clock that nobody touched.
  const auto gained = [&, start = part.phase_cycles(), from = clock.now_us()] {
    return static_cast<double>(part.phase_cycles() - start -
                               static_cast<long double>(clock.now_us() - from) * 10) *
           100; // ns in a cycle
  };
  const auto report = [&](const char* what, auto done) {
    std::printf("%-15s %+8.3f ns, %s\n", what, gained(), done ? "done" : describe(done.error()));
  };
  report("25 ns earlier:", slide(*output, clock, 25e-9));
  report("40 ns later:", slide(*output, clock, -40e-9));

  // The bus fails when the slide is to end, three times. Its start takes 8 transfers.
  controller.inject({.transaction = controller.transactions() + 8,
                     .error = vtr::serial_bus::bus_error::arbitration,
                     .count = 3});
  report("15 ns earlier:", slide(*output, clock, 15e-9));

  controller.inject({.transaction = controller.transactions() + 8,
                     .error = vtr::serial_bus::bus_error::timeout,
                     .count = 0}); // and now for good
  report("a dead bus:", slide(*output, clock, 25e-9));

  controller.clear(); // the bus works again
  report("and again:", slide(*output, clock, 25e-9));
  report("the trim:", output->set_offset(0)); // 0 here: this output has none
  report("20 ns later:", slide(*output, clock, -20e-9));
  // guide: end
}
