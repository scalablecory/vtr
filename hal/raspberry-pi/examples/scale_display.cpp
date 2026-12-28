// The display of a scale on a simulated Raspberry Pi, and what its screen shows.
#include "scale_display.hpp"
#include "parcel_bench.hpp"

#include <cstdio>
#include <initializer_list>
#include <vtr/arm/pl011.hpp>
#include <vtr/core/failure.hpp>

using vtr::time::milliseconds;

int main() {
  static parcel_bench on;
  // The scale sends a line each second, from `second` on.
  const auto sends = [](int second, std::initializer_list<const char*> lines) {
    for (const char* line : lines)
      on.after(seconds(second++) + milliseconds(100), [line] { on.chip.serial_sends(line); });
  };
  const auto shows = [](int second, const char* when) {
    on.after(seconds(second) + milliseconds(500), [when] {
      std::printf("%s\n  [ %s ]\n", when, on.line(0).c_str());
      for (std::size_t row = 1; !on.line(row).empty(); ++row)
        std::printf("  | %s\n", on.line(row).c_str());
    });
  };
  on.after(milliseconds(5), [] { on.chip.serial_sends("2.50 kg\r\n"); }); // of "12.50 kg"
  sends(1, {"12.50 kg\r\n", "12.50 kg\r\n"});
  shows(2, "the Pi is on");
  on.after(seconds(3), [] { on.chip.serial_sends("1", vtr::arm::pl011::dr_fe); }); // a spark
  sends(3, {"3.00 kg\r\n", "13.25 kg\r\n", "13.25 kg\r\n"});
  shows(5, "after a spark on the cable");
  sends(6, {"3.25 kg\r\n", "13.25 kg\r\n", "13.25 kg\r\n"}); // of "13.25 kg"
  shows(6, "the cable was out for a moment");
  sends(9, {"ERR\r\n", "ERR\r\n", "ERR\r\n", "ERR\r\n", "ERR\r\n"});
  shows(13, "somebody leans on the scale");
  sends(14, {"-0.05 kg\r\n", "-0.05 kg\r\n", "-"}); // and the cable is pulled in a line
  shows(15, "it is empty again");
  shows(21, "the cable is pulled");
  sends(3600, {"4.75 kg\r\n", "14.75 kg\r\n", "14.75 kg\r\n"});
  shows(3602, "an hour later it is back");
  on.after(seconds(3603), [] { on.stop.request_cancel(); });

  static decltype(on.chip)::computer_type computer(on.chip);
  try {
    scale_display(computer, on.stop.token());
  } catch (const vtr::failure& e) {
    std::printf("The display does not start: %s\n", e.what());
    return 1;
  }
}
