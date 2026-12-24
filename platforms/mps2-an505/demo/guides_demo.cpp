// The board code that hal/cortex_m's usage guide shows, booted: its example file itself is
// linked into this image (CMakeLists.txt).
#include <vtr/platform/platform.hpp>

// The guide's function.
void watch_door();

int vtr::platform::app_main() noexcept {
  watch_door();
  print("guides demo ok\n");
  return 0;
}
