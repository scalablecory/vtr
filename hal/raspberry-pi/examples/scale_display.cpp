// The display of a scale on a simulated Raspberry Pi, and what its screen shows.
#include "scale_display.hpp"
#include "parcel_bench.hpp"

#include <cstdio>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/failure.hpp>

using vtr::time::seconds;

int main() {
  static parcel_bench on;
  on.after(seconds(1), [] { on.chip.serial_sends("12.50 kg\r\n"); });
  on.after(seconds(2), [] { on.chip.serial_sends("12.75 kg\r\n"); });
  on.after(seconds(3), [] { // a spark
    on.chip.serial_sends("1", vtr::arm::pl011::dr_fe);
    on.chip.serial_sends("13.00 kg\r\n");
  });
  on.after(seconds(6), [] { on.chip.serial_sends("13.25 kg\r\n"); });
  on.after(seconds(7), [] {
    for (std::size_t row = 1; !on.line(row).empty(); ++row)
      std::printf("| %s\n", on.line(row).c_str());
    on.stop.request_cancel();
  });

  static decltype(on.chip)::computer_type computer(on.chip);
  try {
    scale_display(computer, on.stop.token());
  } catch (const vtr::failure& e) {
    std::printf("The display does not start: %s\n", e.what());
    return 1;
  }
}
