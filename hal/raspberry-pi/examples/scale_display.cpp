// The display of a scale on a simulated Raspberry Pi, and what its screen shows.
#include "scale_display.hpp"
#include "parcel_bench.hpp"

#include <cstdio>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/failure.hpp>

using vtr::time::milliseconds;

int main() {
  static parcel_bench on;
  const auto sends = [](std::string_view line) { return [line] { on.chip.serial_sends(line); }; };
  const auto shows = [](const char* when) {
    return [when] {
      std::printf("%s\n", when);
      std::printf("  [ %s ]\n", on.line(0).c_str());
      for (std::size_t row = 1; !on.line(row).empty(); ++row)
        std::printf("  | %s\n", on.line(row).c_str());
    };
  };
  on.after(milliseconds(5), sends("2.50 kg\r\n")); // it was sending "12.50 kg" already
  on.after(milliseconds(900), shows("the Pi is on"));
  on.after(milliseconds(1100), sends("12.50 kg\r\n"));
  on.after(milliseconds(1500), shows("a second later"));
  on.after(milliseconds(2100), [] { // a spark
    on.chip.serial_sends("1", vtr::arm::pl011::dr_fe);
    on.chip.serial_sends("3.00 kg\r\n");
  });
  on.after(milliseconds(3100), sends("13.25 kg\r\n"));
  on.after(milliseconds(3500), shows("after a spark on the cable"));
  on.after(milliseconds(4100), sends("ERR\r\n"));
  on.after(milliseconds(5100), sends("1")); // the cable is pulled in the middle of a line
  on.after(milliseconds(9500), shows("the cable is pulled"));
  on.after(vtr::time::hours(1), sends("4.75 kg\r\n14.75 kg\r\n")); // and is back in another
  on.after(vtr::time::hours(1) + milliseconds(500), [shows] {
    shows("an hour later it is back")();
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
