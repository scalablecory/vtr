// A packing table on a simulated Raspberry Pi, with a scale that answers when it is asked, and what
// its screen shows.
#include "parcel_scale.hpp"
#include "parcel_bench.hpp"

#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>

using vtr::time::milliseconds;

int main() {
  static parcel_bench on;
  static std::string on_the_scale; // what it says; nothing while its cable is out
  on.chip.on_serial_line = [](std::string_view question) {
    if (question != "S" || on_the_scale.empty())
      return;
    on.after(milliseconds(200), [] { on.chip.serial_sends(on_the_scale + "\r\n"); });
  };
  const auto packs = [](int second, const char* code, const char* scale_says) {
    on.after(seconds(second), [=] {
      on_the_scale = scale_says;
      on.scan(code);
    });
  };
  packs(6, "4006381333931", "S S      12.50 kg");
  packs(8, "5901234123457", "S I"); // it still swings
  packs(10, "5901234123457", "S S       0.35 kg");
  packs(12, "9771234567003", ""); // somebody tripped over the cable
  packs(16, "9771234567003", "S S       7.20 kg");
  on.after(seconds(18), [] {
    for (std::size_t row = 1; !on.line(row).empty(); ++row)
      std::printf("%s\n", on.line(row).c_str());
    on.stop.request_cancel();
  });

  static decltype(on.chip)::computer_type computer(on.chip);
  try {
    packing_table(computer, on.stop.token());
  } catch (const vtr::failure& e) {
    std::printf("The packing table does not start: %s\n", e.what());
    return 1;
  }
}
