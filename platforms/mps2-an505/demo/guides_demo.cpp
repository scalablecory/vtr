// The board code that hal/cortex_m's usage guide shows, booted: its example files themselves
// are linked into this image (CMakeLists.txt). The interrupt hook of cortex_m_meter.cpp is on
// the board's dual timer alone (interrupt 5).
#include <vtr/platform/platform.hpp>

// The guide's functions.
void watch_door();
void read_meter();

int vtr::platform::app_main() noexcept {
  watch_door();
  read_meter();
  print("guides demo ok\n");
  return 0;
}
