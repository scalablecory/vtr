// The parcel counter on a simulated Raspberry Pi, and what its screen shows.
#include "parcel_counter.hpp"
#include "parcel_bench.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>

using vtr::time::seconds;

int main() {
  static parcel_bench on;
  const auto look = [](const char* when) {
    std::printf("%s:\n", when);
    for (std::size_t row = 0; !on.line(row).empty(); ++row)
      std::printf("  | %s\n", on.line(row).c_str());
  };
  on.after(seconds(6), [] { on.scan("4006381333931"); });
  on.after(seconds(8), [] { on.scan("5901234123457"); });
  on.after(seconds(9), [&] { look("two parcels"); });
  on.after(seconds(10), [] { on.chip.mailbox.late = true; });
  on.after(seconds(14), [] { on.scan("9771234567003"); });
  on.after(seconds(20), [&] { look("the firmware is silent"); });
  on.after(seconds(21), [] { on.chip.mailbox.late = false; });
  on.after(seconds(40), [&] { look("it answers again"); });
  on.after(seconds(41), [] {
    on.scan("8712345678906");
    on.chip.usb.tt.lose_completes = 1; // the first digit, between the Pi's hub and the Pi
  });
  on.after(seconds(44), [] { on.scan("9771234567003"); }); // to be sure
  on.after(seconds(45), [] { on.scan("8712345678906"); });
  on.after(seconds(46), [&] { look("a digit was lost, and the last two parcels scanned again"); });
  on.after(seconds(47), [] { on.stop.request_cancel(); });

  static decltype(on.chip)::computer_type computer(on.chip);
  try {
    parcel_counter(computer, on.stop.token());
  } catch (const vtr::failure& e) {
    std::printf("The parcel counter does not start: %s\n", e.what());
    return 1;
  }
}
