// The display of a scale as the image that a Raspberry Pi's firmware starts, on this project's own
// start-up. platforms/aarch64-kernel makes it and boots it on QEMU's raspi3b; no real Pi has.
#include "scale_display.hpp"
#include <vtr/core/failure.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/platform/raspberry_pi.hpp>

int vtr::platform::app_main() noexcept try {
  static pi::computer<raspberry_pi_start_up> computer;
  scale_display(computer); // until the power is off
  return 0;
} catch (const vtr::failure& failed) { // no part of it runs yet, and there may be no screen
  print("The display does not start: %s\n", failed.what());
  return 1;
}
