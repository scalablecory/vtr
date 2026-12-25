// What unwind's usage guide shows: a program that asks how it got to a place, and then reads
// through a null pointer.tools/symbolize/symbolize.py names each function from
// the image's ELF file (guides_panic_qemu), also those that the compiler built into another.

// guide: image
#include <vtr/platform/platform.hpp>

struct tank {
  int liters;
};

void fill(tank& t) {
  t.liters = 2;
  vtr::platform::print_trace(); // who fills it, and when?
}

void make_coffee(const tank* t) {
  if (t->liters == 0)
    vtr::platform::print("no water\n");
}

tank big;
tank* spare = nullptr; // nobody has put one in

int vtr::platform::app_main() noexcept {
  fill(big);
  make_coffee(&big);
  make_coffee(spare);
  return 0;
}
// guide: end
