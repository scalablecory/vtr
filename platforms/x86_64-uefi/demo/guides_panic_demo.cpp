// What unwind's usage guide shows: a panic a few calls deep prints the way to it, and
// tools/symbolize/symbolize.py names each function from the image's ELF file
// (guides_panic_qemu). The functions are kept apart, or the optimizer makes one of them.
#include <vtr/core/panic.hpp>
#include <vtr/platform/platform.hpp>

namespace {
volatile int cups = 0;
} // namespace

[[gnu::noinline]] void pump_water(int liters) {
  if (liters == 0)
    vtr::panic("the tank is empty");
  cups = cups + 1; // work after the call: it is no tail call
}

[[gnu::noinline]] void make_coffee(int liters) {
  pump_water(liters);
  cups = cups + 1;
}

int vtr::platform::app_main() noexcept {
  make_coffee(1);
  make_coffee(0);
  return 1;
}
