// What unwind's usage guide shows: a program that prints the way to where it is, with the
// guide's own function (unwind_image.cpp, linked into this image), and a panic a few calls deep
// that prints it by itself. tools/symbolize/symbolize.py names each function from the image's
// ELF file (guides_panic_qemu). The functions are kept apart, or the optimizer makes one of
// them.
#include <vtr/core/panic.hpp>
#include <vtr/platform/platform.hpp>

// The guide's.
struct way {
  void (*print)(const char* format, ...) noexcept;
  unsigned frames = 0;
};
void print_way_here(way to_here);

namespace {
volatile int cups = 0;
} // namespace

[[gnu::noinline]] void fill_tank() {
  print_way_here({vtr::platform::print});
  cups = 0; // work after the call: it is no tail call
}

[[gnu::noinline]] void pump_water(int liters) {
  if (liters == 0)
    vtr::panic("the tank is empty");
  cups = cups + 1;
}

[[gnu::noinline]] void make_coffee(int liters) {
  pump_water(liters);
  cups = cups + 1;
}

int vtr::platform::app_main() noexcept {
  fill_tank();
  make_coffee(1);
  make_coffee(0);
  return 1;
}
