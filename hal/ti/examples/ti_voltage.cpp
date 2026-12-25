// Sets a DAC8830's output in volts, and holds the voltage a meter would show against it.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/dac8830.hpp>
#include <vtr/ti/testing/dac8830_model.hpp>

namespace dac8830 = vtr::ti::dac8830;

// guide: volts
constexpr double reference = 4.096; // volts, on the DAC's VREF pin

// False: the DAC cannot give this voltage and the pin keeps what it has, or the write failed.
bool set_volts(auto& dac, double volts) {
  if (!(volts >= 0 && volts <= reference)) // written so that it also refuses NaN
    return false;
  const double code = std::round(volts / reference * 65536);
  return dac.write(static_cast<std::uint16_t>(std::min(code, 65535.0))).has_value();
}
// guide: end

int main() {
  // guide: bus
  vtr::serial_bus::sim::spi_controller<1> controller; // the bench: one chip select
  vtr::ti::testing::dac8830_model part;
  controller.attach(0, part);

  // From here on, as on a board.
  vtr::serial_bus::spi_device bus(
      controller,
      {.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz});
  dac8830::dac dac(bus);
  // guide: end
  for (const double volts : {0.5, 2.5, 3.3, reference, 5.0, -1.0}) {
    const bool done = set_volts(dac, volts);
    std::printf("asked for %.4f V%s, the pin holds %.4f V\n", volts, done ? "" : ": not set",
                part.volts(reference));
  }
}
