// The board code that hal/riscv's usage guide shows, booted: its example file itself is linked
// into this image (CMakeLists.txt). It ends in a stack overflow.
#include <vtr/platform/platform.hpp>

// The guide's function.
void paint_floors();

int vtr::platform::app_main() noexcept {
  paint_floors();
  print("guides: the stack held a hall\n");
  return 0;
}
