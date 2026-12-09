// The smallest image on the platform: boot, the machine set up, a line out, exit.
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  platform::print("boot smoke ok\n");
  return 0;
}
