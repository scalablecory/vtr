// Verifies the exception path: an invalid opcode must be reported on the serial console
// and end the run with a failure status.
#include <vtr/platform/platform.hpp>

int vtr::platform::app_main() noexcept {
  platform::print("about to execute ud2\n");
  asm volatile("ud2");
  return 0;
}
