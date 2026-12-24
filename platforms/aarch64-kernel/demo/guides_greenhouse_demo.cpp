// The program of hal/aarch64's usage guide, booted: the example file itself is linked into this
// image (CMakeLists.txt). It has no thermometer, so the run ends in the report of a null pointer.
#include <vtr/platform/platform.hpp>

struct thermometer;
void greenhouse(const thermometer* sensor);

int vtr::platform::app_main() noexcept {
  greenhouse(nullptr);
  return 0;
}
